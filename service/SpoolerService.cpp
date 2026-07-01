/**
 * service/SpoolerService.cpp — Core spooler logic, printer threading, job management.
 *
 * This file implements the heart of the print spooler simulator. Every public
 * method acquires spoolerMutex_ before touching shared data structures, and
 * releases it before any blocking I/O or sleeps.
 */

#include "service/SpoolerService.h"
#include "storage/FileManager.h"
#include "model/PrintJob.h"

#include <sstream>
#include <iomanip>
#include <chrono>
#include <stdexcept>
#include <algorithm>

// ── Constructor / Destructor ──────────────────────────────────────────────────

SpoolerService::SpoolerService(const std::string& stateFilePath,
                                AuditService& auditService,
                                double speedMultiplier)
    : heap_(64),          // Initial heap capacity of 64 jobs
      jobIndex_(64),      // Initial hashmap capacity of 64 buckets
      running_(false),
      speedMultiplier_(speedMultiplier),
      stateFilePath_(stateFilePath),
      lastSavedTime_("--:--:--"),
      nextJobId_(1),
      audit_(auditService)
{
    // Create the 5 virtual printers with varying base speeds for realism
    // Speeds: 0.3, 0.5, 0.3, 0.7, 0.3 pages per second (at 1× multiplier)
    // This means a 10-page job takes ~14-33 seconds, visible in the UI
    printers_.emplace_back(std::make_unique<Printer>(1, 0.3));
    printers_.emplace_back(std::make_unique<Printer>(2, 0.5));
    printers_.emplace_back(std::make_unique<Printer>(3, 0.3));
    printers_.emplace_back(std::make_unique<Printer>(4, 0.7));
    printers_.emplace_back(std::make_unique<Printer>(5, 0.3));
}

SpoolerService::~SpoolerService() {
    // Ensure graceful shutdown if not already done
    if (running_.load()) {
        running_.store(false);
        jobAvailable_.notify_all();
        for (auto& t : printerThreads_) {
            if (t.joinable()) t.join();
        }
    }
}

// ── Lifecycle ─────────────────────────────────────────────────────────────────

void SpoolerService::initialize(const std::string& username) {
    // ── Load persisted state from disk ────────────────────────────────────────
    int savedNextId = 1;
    auto loadedJobs = FileManager::loadQueueState(stateFilePath_, savedNextId);

    {
        std::lock_guard<std::mutex> lock(spoolerMutex_);
        // Clear any leftover state from a previous session (supports re-login)
        allJobs_.clear();
        heap_.clear();
        jobIndex_.clear();
        nextJobId_.store(savedNextId);

        for (auto& job : loadedJobs) {
            if (!job) continue;

            allJobs_.push_back(job);

            // Only non-canceled jobs go into the lookup index
            if (job->status != JobStatus::CANCELED) {
                jobIndex_.insert(job->jobId, job);
            }
            // Only QUEUED jobs go into the heap
            if (job->status == JobStatus::QUEUED) {
                heap_.insert(job);
            }
        }
    }

    // ── Start printer threads ─────────────────────────────────────────────────
    running_.store(true);
    printerThreads_.reserve(NUM_PRINTERS);
    for (int i = 0; i < NUM_PRINTERS; ++i) {
        printerThreads_.emplace_back([this, i]() {
            printerLoop(i + 1); // Printer IDs are 1-indexed
        });
    }

    // Log session start
    audit_.log(AuditEventType::SESSION_STARTED, "", "Spooler initialized", username);
    autoSave();
}

void SpoolerService::shutdown(const std::string& username) {
    // Signal all threads to terminate
    running_.store(false);
    jobAvailable_.notify_all(); // Wake all waiting printer threads

    // Wait for all printer threads to finish their current job and exit
    for (auto& t : printerThreads_) {
        if (t.joinable()) t.join();
    }
    printerThreads_.clear();

    // Log session end and flush everything to disk
    audit_.log(AuditEventType::SESSION_ENDED, "", "Spooler shut down", username);
    autoSave();

    // Export full audit log to file
    FileManager::saveAuditLog(audit_.getLogs(),
        stateFilePath_.substr(0, stateFilePath_.rfind('/') + 1) + "audit_log.txt");
}

// ── Job Management ────────────────────────────────────────────────────────────

std::string SpoolerService::addJob(const std::string& docName,
                                    int pages,
                                    int priority,
                                    const std::string& username)
{
    // Generate unique ID before acquiring lock (atomic, lock-free)
    std::string jobId = generateJobId();

    auto job = std::make_shared<PrintJob>(jobId, docName, pages, priority, username);
    job->markQueued(); // Transition: SUBMITTED → QUEUED

    {
        std::lock_guard<std::mutex> lock(spoolerMutex_);

        // Add to all three containers
        allJobs_.push_back(job);
        jobIndex_.insert(jobId, job);
        heap_.insert(job);

        // Log the event (inside lock so audit is consistent with state)
        audit_.log(AuditEventType::JOB_ADDED, jobId,
                   docName + " | Pages:" + std::to_string(pages)
                   + " | P" + std::to_string(priority),
                   username);
    }

    // Wake one printer thread to pick up the new job
    jobAvailable_.notify_one();

    autoSave();
    return jobId;
}

bool SpoolerService::cancelJob(const std::string& jobId,
                                const std::string& byUser,
                                std::string& errorMsg)
{
    std::lock_guard<std::mutex> lock(spoolerMutex_);

    // Look up in the active job index
    auto* jobPtr = jobIndex_.get(jobId);
    if (jobPtr == nullptr) {
        errorMsg = "Job '" + jobId + "' not found or already canceled.";
        return false;
    }

    auto job = *jobPtr;

    // Cannot cancel a job that's currently PRINTING
    if (job->status == JobStatus::PRINTING) {
        errorMsg = "Cannot cancel job '" + jobId + "' while it is printing.";
        return false;
    }

    // If QUEUED, remove from heap
    if (job->status == JobStatus::QUEUED) {
        removeFromHeap(job);
    }

    // Remove from the O(1) index (but keep in allJobs_ for display history)
    jobIndex_.remove(jobId);
    job->markCanceled();

    audit_.log(AuditEventType::JOB_CANCELED, jobId,
               "Canceled by " + byUser, byUser);

    // NOTE: Do NOT call autoSave() under the lock — it would deadlock.
    // autoSave() is called by the wrapper public methods.
    return true;
}

bool SpoolerService::updatePriority(const std::string& jobId,
                                     int newPriority,
                                     const std::string& byUser,
                                     std::string& errorMsg)
{
    if (newPriority < 1 || newPriority > 5) {
        errorMsg = "Priority must be between 1 (highest) and 5 (lowest).";
        return false;
    }

    std::lock_guard<std::mutex> lock(spoolerMutex_);

    auto* jobPtr = jobIndex_.get(jobId);
    if (jobPtr == nullptr) {
        errorMsg = "Job '" + jobId + "' not found.";
        return false;
    }

    auto job = *jobPtr;

    if (job->status == JobStatus::PRINTING) {
        errorMsg = "Cannot change priority of a job that is currently printing.";
        return false;
    }
    if (job->status == JobStatus::COMPLETED || job->status == JobStatus::CANCELED) {
        errorMsg = "Cannot change priority of a completed or canceled job.";
        return false;
    }

    int oldPriority = job->priority;
    job->priority   = newPriority;
    job->lastUpdatedAt = currentTimestamp();

    // If QUEUED (in the heap), we need to re-heapify after updating the key.
    // Strategy: find the job's index in the heap, update the value there.
    // Because the heap stores shared_ptr and the pointer itself hasn't changed,
    // we find by pointer equality, then call updateKey to re-heapify.
    if (job->status == JobStatus::QUEUED) {
        int idx = heap_.findIndex(job);
        if (idx >= 0) {
            // updateKey replaces value at idx and calls siftUp + siftDown
            heap_.updateKey(idx, job);
        }
    }

    audit_.log(AuditEventType::JOB_UPDATED, jobId,
               "Priority changed from P" + std::to_string(oldPriority)
               + " to P" + std::to_string(newPriority),
               byUser);

    return true;
}

bool SpoolerService::delayJob(const std::string& jobId,
                               const std::string& reason,
                               const std::string& byUser,
                               std::string& errorMsg)
{
    if (reason.empty()) {
        errorMsg = "A delay reason is required.";
        return false;
    }

    std::lock_guard<std::mutex> lock(spoolerMutex_);

    auto* jobPtr = jobIndex_.get(jobId);
    if (jobPtr == nullptr) {
        errorMsg = "Job '" + jobId + "' not found.";
        return false;
    }

    auto job = *jobPtr;

    if (job->status != JobStatus::QUEUED) {
        errorMsg = "Only QUEUED jobs can be delayed (current status: "
                   + statusToString(job->status) + ").";
        return false;
    }

    // Remove from heap — printers will no longer see this job
    removeFromHeap(job);
    job->markDelayed(reason);

    audit_.log(AuditEventType::JOB_DELAYED, jobId,
               "Reason: " + reason, byUser);

    return true;
}

bool SpoolerService::restoreJob(const std::string& jobId,
                                 const std::string& byUser,
                                 std::string& errorMsg)
{
    std::lock_guard<std::mutex> lock(spoolerMutex_);

    auto* jobPtr = jobIndex_.get(jobId);
    if (jobPtr == nullptr) {
        errorMsg = "Job '" + jobId + "' not found.";
        return false;
    }

    auto job = *jobPtr;

    if (job->status != JobStatus::DELAYED) {
        errorMsg = "Only DELAYED jobs can be restored (current status: "
                   + statusToString(job->status) + ").";
        return false;
    }

    job->markRestored(); // DELAYED → QUEUED

    // Re-insert into heap so printers can pick it up
    heap_.insert(job);

    audit_.log(AuditEventType::JOB_RESTORED, jobId,
               "Restored to queue", byUser);

    // Wake printer threads — there's now a new available job
    // (notify_all since multiple printers could be idle)
    jobAvailable_.notify_all();

    return true;
}

// ── Printer Management ────────────────────────────────────────────────────────

bool SpoolerService::setPrinterOffline(int printerId,
                                        const std::string& byUser,
                                        std::string& errorMsg)
{
    if (printerId < 1 || printerId > NUM_PRINTERS) {
        errorMsg = "Invalid printer ID.";
        return false;
    }

    std::lock_guard<std::mutex> lock(spoolerMutex_);
    Printer& p = *printers_[static_cast<size_t>(printerId - 1)];

    if (p.status == PrinterStatus::PRINTING) {
        errorMsg = "Printer-" + std::to_string(printerId)
                   + " is currently printing. It will go offline after the current job.";
        // We still set it offline — the printer loop checks isAvailable() before picking up new jobs
        p.status = PrinterStatus::OFFLINE;
    } else {
        p.setOffline();
    }

    audit_.log(AuditEventType::PRINTER_STATUS_CHANGED,
               "", "Printer-" + std::to_string(printerId) + " → OFFLINE", byUser);
    return true;
}

bool SpoolerService::setPrinterOnline(int printerId,
                                       const std::string& byUser,
                                       std::string& errorMsg)
{
    if (printerId < 1 || printerId > NUM_PRINTERS) {
        errorMsg = "Invalid printer ID.";
        return false;
    }

    std::lock_guard<std::mutex> lock(spoolerMutex_);
    Printer& p = *printers_[static_cast<size_t>(printerId - 1)];
    p.setOnline();

    audit_.log(AuditEventType::PRINTER_STATUS_CHANGED,
               "", "Printer-" + std::to_string(printerId) + " → ONLINE", byUser);

    // Wake printer threads — this printer can now accept jobs
    jobAvailable_.notify_all();
    return true;
}

// ── Data Query ─────────────────────────────────────────────────────────────────

std::vector<std::shared_ptr<PrintJob>> SpoolerService::getAllJobs() const {
    std::lock_guard<std::mutex> lock(spoolerMutex_);
    return allJobs_; // Return copy of shared_ptr vector (safe, ref-counted)
}

std::vector<std::shared_ptr<PrintJob>> SpoolerService::getHeapSnapshot() const {
    std::lock_guard<std::mutex> lock(spoolerMutex_);
    return heap_.toArray();
}

std::vector<const Printer*> SpoolerService::getPrinters() const {
    std::lock_guard<std::mutex> lock(spoolerMutex_);
    std::vector<const Printer*> result;
    result.reserve(static_cast<size_t>(NUM_PRINTERS));
    for (const auto& p : printers_) {
        result.push_back(p.get());
    }
    return result;
}

DashboardStats SpoolerService::getDashboardStats() const {
    std::lock_guard<std::mutex> lock(spoolerMutex_);

    DashboardStats stats;
    stats.lastSaved = lastSavedTime_;

    for (const auto& job : allJobs_) {
        switch (job->status) {
            case JobStatus::QUEUED:    ++stats.totalQueued;    break;
            case JobStatus::DELAYED:   ++stats.totalDelayed;   break;
            case JobStatus::PRINTING:  ++stats.totalPrinting;  break;
            case JobStatus::COMPLETED: ++stats.totalCompleted; break;
            case JobStatus::CANCELED:  ++stats.totalCanceled;  break;
            default: break;
        }
    }

    for (const auto& p : printers_) {
        if (p->status == PrinterStatus::PRINTING) ++stats.activePrinters;
        if (p->status != PrinterStatus::OFFLINE)  ++stats.onlinePrinters;
    }

    // Heap root display
    if (!heap_.isEmpty()) {
        const auto& root = heap_.peek();
        stats.heapRoot = root->jobId + " [P" + std::to_string(root->priority)
                         + "] " + root->documentName;
    } else {
        stats.heapRoot = "(empty)";
    }

    return stats;
}

std::string SpoolerService::getLastSavedTime() const {
    std::lock_guard<std::mutex> lock(spoolerMutex_);
    return lastSavedTime_;
}

void SpoolerService::setSpeedMultiplier(double m) {
    speedMultiplier_.store(m);
}

// ── Auto-Save ─────────────────────────────────────────────────────────────────

void SpoolerService::autoSave() {
    std::vector<std::shared_ptr<PrintJob>> jobsToSave;
    int currentId;

    {
        std::lock_guard<std::mutex> lock(spoolerMutex_);
        // Save all non-canceled jobs
        for (const auto& job : allJobs_) {
            if (job->status != JobStatus::CANCELED) {
                jobsToSave.push_back(job);
            }
        }
        currentId = nextJobId_.load();
    }

    // File I/O performed outside the lock to avoid blocking printer threads
    bool ok = FileManager::saveQueueState(jobsToSave, currentId, stateFilePath_);

    {
        std::lock_guard<std::mutex> lock(spoolerMutex_);
        if (ok) {
            lastSavedTime_ = currentTimestamp();
        }
    }
}

// ── Private: Printer Thread Loop ──────────────────────────────────────────────

void SpoolerService::printerLoop(int printerId) {
    Printer& printer = *printers_[static_cast<size_t>(printerId - 1)];

    while (running_.load(std::memory_order_acquire)) {
        std::shared_ptr<PrintJob> job;

        // ── Phase 1: Wait for a job (hold lock) ───────────────────────────────
        {
            std::unique_lock<std::mutex> lock(spoolerMutex_);

            // Sleep until: system shutting down, OR a job is available AND
            // this printer is online (IDLE).
            jobAvailable_.wait(lock, [&]() {
                return !running_.load(std::memory_order_relaxed)
                    || (hasAvailableJob() && printer.isAvailable());
            });

            // Check shutdown signal
            if (!running_.load(std::memory_order_relaxed)) break;

            // Double-check: this printer must be available
            if (!printer.isAvailable()) continue;

            // Dequeue the highest-priority QUEUED job
            if (heap_.isEmpty()) continue;
            job = heap_.extractMin();

            // Transition: QUEUED → PRINTING
            job->markPrinting(printerId);
            printer.startJob(job->jobId, job->documentName, job->pages);

            // Audit the start event (inside lock for consistency)
            audit_.log(AuditEventType::JOB_STARTED_PRINTING, job->jobId,
                       "Assigned to Printer-" + std::to_string(printerId),
                       job->submittedBy);
        }
        // ── Lock released — simulate printing outside the lock ────────────────

        // ── Phase 2: Simulate page-by-page printing ───────────────────────────
        simulatePrinting(printer, job->pages);

        // ── Phase 3: Mark complete (re-acquire lock) ──────────────────────────
        {
            std::lock_guard<std::mutex> lock(spoolerMutex_);

            // Check if printer was taken offline while printing
            // (We still complete the current job — offline takes effect next iteration)
            job->markCompleted();
            printer.completeJob();

            audit_.log(AuditEventType::JOB_COMPLETED, job->jobId,
                       "Completed by Printer-" + std::to_string(printerId)
                       + " | Pages: " + std::to_string(job->pages),
                       job->submittedBy);
        }

        // Auto-save after each job completion (outside lock)
        autoSave();

        // If printer is now OFFLINE (set while printing), don't notify self
        // The printer loop will check isAvailable() on the next iteration
    }
}

// ── Private: Printing Simulation ──────────────────────────────────────────────

void SpoolerService::simulatePrinting(Printer& printer, int totalPages) {
    double speed  = printer.pagesPerSecond * speedMultiplier_.load(std::memory_order_relaxed);
    if (speed <= 0.0) speed = 0.1; // Safety: never divide by zero

    // Time to print one page in milliseconds
    auto msPerPage = static_cast<int>(1000.0 / speed);

    for (int page = 0; page < totalPages; ++page) {
        if (!running_.load(std::memory_order_relaxed)) break; // Abort on shutdown

        std::this_thread::sleep_for(std::chrono::milliseconds(msPerPage));

        // Update atomic progress counter (safe to read from UI thread at any time)
        printer.pagesCompleted.store(page + 1, std::memory_order_relaxed);
    }
}

// ── Private: ID Generation ────────────────────────────────────────────────────

std::string SpoolerService::generateJobId() {
    // fetch_add is atomic — no lock needed for the counter itself.
    int id = nextJobId_.fetch_add(1, std::memory_order_relaxed);

    std::ostringstream oss;
    oss << "JOB-" << std::setfill('0') << std::setw(4) << id;
    return oss.str();
}

// ── Private: Heap Utilities ───────────────────────────────────────────────────

void SpoolerService::removeFromHeap(const std::shared_ptr<PrintJob>& job) {
    // Linear scan for the job in the heap, then removeAt (O(n) + O(log n))
    int idx = heap_.findIndex(job);
    if (idx >= 0) {
        heap_.removeAt(idx);
    }
}

bool SpoolerService::hasAvailableJob() const {
    // Called inside the condition_variable predicate (lock already held)
    return !heap_.isEmpty();
}
