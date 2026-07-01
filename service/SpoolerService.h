#pragma once
/**
 * service/SpoolerService.h — Central orchestrator for the print spooler system.
 *
 * This is the "brain" of the application. It owns all active data structures,
 * manages 5 concurrent printer threads, and exposes a thread-safe API for
 * the UI layer to call.
 *
 * ARCHITECTURE:
 *   ┌─────────────────────────────────────────────────────────────┐
 *   │  UI LAYER (TUIRenderer)                                     │
 *   │       ↕ calls SpoolerService methods                        │
 *   ├─────────────────────────────────────────────────────────────┤
 *   │  SERVICE LAYER (SpoolerService)                             │
 *   │  Owns: MinHeap<>, HashMap<>, vector<Printer>                │
 *   │  Manages: 5 printer std::threads + mutex + condvar          │
 *   ├─────────────────────────────────────────────────────────────┤
 *   │  DATA STRUCTURE LAYER (MinHeap, HashMap, PrintJob, Printer) │
 *   └─────────────────────────────────────────────────────────────┘
 *
 * THREADING MODEL:
 *   - 5 std::thread instances (one per printer) run printerLoop().
 *   - spoolerMutex_ guards heap_, jobIndex_, printers_, and allJobs_.
 *   - jobAvailable_ (std::condition_variable) wakes sleeping printer threads
 *     when a new job is added or a delayed job is restored.
 *   - running_ (std::atomic<bool>) signals graceful shutdown to all threads.
 *   - The UI reads snapshot data (getDashboardStats, getAllJobs, etc.) while
 *     briefly holding spoolerMutex_ to avoid torn reads.
 *
 * JOB CONTAINER DESIGN:
 *   - allJobs_   : Owns all PrintJob objects via shared_ptr. Source of truth.
 *   - heap_      : Contains shared_ptr to QUEUED jobs only (no DELAYED/COMPLETED).
 *   - jobIndex_  : HashMap for O(1) lookup. Contains all jobs EXCEPT CANCELED.
 *   - When delayed: removed from heap_, kept in jobIndex_ + allJobs_.
 *   - When canceled: removed from heap_ + jobIndex_, kept in allJobs_ (for display).
 *   - When completed: removed from heap_, kept in jobIndex_ + allJobs_.
 */

#include "ds/MinHeap.h"
#include "ds/HashMap.h"
#include "model/PrintJob.h"
#include "model/Printer.h"
#include "service/AuditService.h"

#include <vector>
#include <string>
#include <memory>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>

// ── Job Comparator for MinHeap ────────────────────────────────────────────────

/**
 * JobCompare — Defines min-heap ordering for shared_ptr<PrintJob>.
 * Returns true when 'a' should be ABOVE 'b' in the heap:
 *   Priority 1 is highest → lowest priority number = root of min-heap.
 *   Tie-break: earlier submission time (lexicographic on "HH:MM:SS") wins.
 */
struct JobCompare {
    bool operator()(const std::shared_ptr<PrintJob>& a,
                    const std::shared_ptr<PrintJob>& b) const noexcept
    {
        if (a->priority != b->priority)
            return a->priority < b->priority; // Lower number = higher priority
        return a->submittedAt < b->submittedAt; // Earlier submission wins tie
    }
};

// ── Dashboard Stats Struct ────────────────────────────────────────────────────

/** Snapshot of system statistics for the dashboard panel. */
struct DashboardStats {
    int totalQueued    = 0;  ///< Jobs currently in the heap (QUEUED state)
    int totalDelayed   = 0;  ///< Jobs in DELAYED state
    int totalPrinting  = 0;  ///< Jobs currently PRINTING
    int totalCompleted = 0;  ///< Jobs in COMPLETED state
    int totalCanceled  = 0;  ///< Jobs in CANCELED state
    int activePrinters = 0;  ///< Printers currently PRINTING (not IDLE or OFFLINE)
    int onlinePrinters = 0;  ///< Printers that are IDLE or PRINTING (not OFFLINE)
    std::string heapRoot;    ///< Display string for the current heap root job
    std::string lastSaved;   ///< "HH:MM:SS" of last successful auto-save
};

// ── SpoolerService Class ──────────────────────────────────────────────────────

class SpoolerService {
public:
    /** Number of virtual printers simulated. */
    static constexpr int NUM_PRINTERS = 5;

    /**
     * @param stateFilePath   Path to the persistent job queue file.
     * @param auditService    Reference to the shared audit logger (not owned).
     * @param speedMultiplier Printing speed factor (10.0 = demo mode, 1.0 = real-time).
     */
    SpoolerService(const std::string& stateFilePath,
                   AuditService& auditService,
                   double speedMultiplier = 1.0);

    ~SpoolerService();

    // Non-copyable, non-movable
    SpoolerService(const SpoolerService&) = delete;
    SpoolerService& operator=(const SpoolerService&) = delete;

    // ── Lifecycle ────────────────────────────────────────────────────────────

    /**
     * initialize — Loads saved state from disk and starts printer threads.
     * Must be called once before any other method.
     * @param username  The logged-in username (for audit log attribution).
     */
    void initialize(const std::string& username);

    /**
     * shutdown — Signals all printer threads to stop, waits for them to finish,
     * then flushes all state to disk. Safe to call from signal handlers via
     * the static shutdownFlag.
     */
    void shutdown(const std::string& username);

    // ── Job Management API (thread-safe) ─────────────────────────────────────

    /**
     * addJob — Creates a new PrintJob, inserts it into the heap and index,
     * and signals printer threads.
     *
     * @return The generated Job ID string (e.g., "JOB-0042").
     */
    std::string addJob(const std::string& docName,
                       int pages,
                       int priority,
                       const std::string& username);

    /**
     * cancelJob — Removes a job from the heap and index.
     * Terminal state: the job stays in allJobs_ for display history.
     *
     * @param jobId     Job to cancel.
     * @param byUser    Username performing the cancel (for audit + role check).
     * @param errorMsg  Populated on failure.
     * @return true on success.
     */
    bool cancelJob(const std::string& jobId,
                   const std::string& byUser,
                   std::string& errorMsg);

    /**
     * updatePriority — Changes a queued job's priority and re-heapifies.
     * Only works on QUEUED or DELAYED jobs (not PRINTING or COMPLETED).
     *
     * @return true on success.
     */
    bool updatePriority(const std::string& jobId,
                        int newPriority,
                        const std::string& byUser,
                        std::string& errorMsg);

    /**
     * delayJob — Moves a QUEUED job to DELAYED state.
     * Removes it from the heap; printers will not touch it.
     *
     * @param reason    Mandatory explanation for the delay.
     * @return true on success.
     */
    bool delayJob(const std::string& jobId,
                  const std::string& reason,
                  const std::string& byUser,
                  std::string& errorMsg);

    /**
     * restoreJob — Moves a DELAYED job back to QUEUED state.
     * Re-inserts into the heap and signals printer threads.
     *
     * @return true on success.
     */
    bool restoreJob(const std::string& jobId,
                    const std::string& byUser,
                    std::string& errorMsg);

    // ── Printer Management API (ADMIN only — caller enforces) ────────────────

    /**
     * setPrinterOffline — Takes a printer offline. Will not interrupt a
     * running job; the printer goes OFFLINE after its current job finishes.
     */
    bool setPrinterOffline(int printerId, const std::string& byUser, std::string& errorMsg);

    /**
     * setPrinterOnline — Brings an offline printer back into service.
     */
    bool setPrinterOnline(int printerId, const std::string& byUser, std::string& errorMsg);

    // ── Data Query API (thread-safe snapshots) ────────────────────────────────

    /** Returns a sorted snapshot of all jobs for the queue table. */
    std::vector<std::shared_ptr<PrintJob>> getAllJobs() const;

    /** Returns a snapshot of the heap's internal array (in heap order). */
    std::vector<std::shared_ptr<PrintJob>> getHeapSnapshot() const;

    /** Returns a copy of all printer states. */
    std::vector<const Printer*> getPrinters() const;

    /** Returns a dashboard statistics snapshot. */
    DashboardStats getDashboardStats() const;

    /** Returns the last-saved timestamp string. */
    std::string getLastSavedTime() const;

    /** Returns the speed multiplier currently in use. */
    double getSpeedMultiplier() const { return speedMultiplier_; }

    /** Sets the speed multiplier (thread-safe). */
    void setSpeedMultiplier(double m);

    // ── Auto-Save ─────────────────────────────────────────────────────────────

    /**
     * autoSave — Serializes current state to disk silently.
     * Called internally after every significant action.
     * Also callable from the auto-save background thread.
     */
    void autoSave();

private:
    // ── Data Structures ───────────────────────────────────────────────────────

    /** Min-heap of QUEUED jobs. Root = highest priority (priority 1). */
    MinHeap<std::shared_ptr<PrintJob>, JobCompare> heap_;

    /** O(1) index for all non-canceled jobs, keyed by Job ID string. */
    HashMap<std::string, std::shared_ptr<PrintJob>> jobIndex_;

    /** Complete history of all created jobs (including canceled). */
    std::vector<std::shared_ptr<PrintJob>> allJobs_;

    /** The 5 virtual printers. */
    std::vector<std::unique_ptr<Printer>> printers_;

    // ── Threading ─────────────────────────────────────────────────────────────

    /** One thread per printer. */
    std::vector<std::thread> printerThreads_;

    /** Protects heap_, jobIndex_, allJobs_, and all Printer state fields. */
    mutable std::mutex spoolerMutex_;

    /** Wakes sleeping printer threads when a new QUEUED job is available. */
    std::condition_variable jobAvailable_;

    /** Set to false to signal graceful shutdown to all printer threads. */
    std::atomic<bool> running_;

    /** Speed multiplier for simulated printing (10.0 = demo mode). */
    std::atomic<double> speedMultiplier_;

    // ── Persistence ───────────────────────────────────────────────────────────

    std::string    stateFilePath_;   ///< Path to spooler_state.dat
    std::string    lastSavedTime_;   ///< "HH:MM:SS" of last successful save

    /** Atomic counter for unique job IDs. Persisted across sessions. */
    std::atomic<int> nextJobId_;

    // ── Services ──────────────────────────────────────────────────────────────

    AuditService& audit_; ///< Non-owned reference to the shared audit service

    // ── Private Methods ───────────────────────────────────────────────────────

    /**
     * printerLoop — The main function executed by each printer thread.
     * Loops: wait → dequeue → print → complete → repeat, until running_ == false.
     */
    void printerLoop(int printerId);

    /**
     * simulatePrinting — Sleeps incrementally to simulate page-by-page printing.
     * Updates the printer's atomic pagesCompleted counter after each page.
     * Runs OUTSIDE the spoolerMutex_ to allow other operations during printing.
     */
    void simulatePrinting(Printer& printer, int totalPages);

    /**
     * generateJobId — Thread-safely generates the next unique Job ID string.
     * Format: "JOB-XXXX" (zero-padded to 4 digits minimum).
     */
    std::string generateJobId();

    /**
     * removeFromHeap — Finds and removes a job from the heap by pointer.
     * O(n) scan + O(log n) removal.
     */
    void removeFromHeap(const std::shared_ptr<PrintJob>& job);

    /**
     * hasAvailableJob — Returns true if the heap has at least one QUEUED job.
     * Called inside the printer thread's condition_variable predicate.
     * Must be called under spoolerMutex_.
     */
    bool hasAvailableJob() const;
};
