#pragma once
/**
 * model/Printer.h — Virtual printer simulation model.
 *
 * Each of the 5 virtual printers is represented by a Printer instance.
 * The printer simulation runs in its own std::thread (managed by SpoolerService).
 * Progress fields use std::atomic<> for safe cross-thread reading by the UI.
 *
 * Printer states:
 *   IDLE     — powered on, waiting for a job
 *   PRINTING — actively processing a job (simulating page-by-page output)
 *   OFFLINE  — taken offline by ADMIN; will not accept new jobs
 */

#include <string>
#include <atomic>
#include <memory>

// Forward declare to avoid circular include
class PrintJob;

// ── Printer Status Enum ──────────────────────────────────────────────────────

enum class PrinterStatus {
    IDLE,       ///< Ready and waiting for work
    PRINTING,   ///< Currently printing a document
    OFFLINE     ///< Taken offline by administrator
};

/** Returns the display label for a printer status. */
inline std::string printerStatusToString(PrinterStatus s) {
    switch (s) {
        case PrinterStatus::IDLE:     return "Idle";
        case PrinterStatus::PRINTING: return "Printing";
        case PrinterStatus::OFFLINE:  return "Offline";
        default:                      return "Unknown";
    }
}

// ── Printer Class ────────────────────────────────────────────────────────────

/**
 * Printer — Represents one of the 5 virtual printers in the spooler.
 *
 * This is a lightweight data container. The actual printing loop logic lives
 * in SpoolerService::printerLoop() so that the model layer stays pure.
 *
 * Thread safety:
 *   - pagesCompleted and totalPages are atomic — readable from UI thread at any time.
 *   - status is read under the spoolerMutex by the service layer.
 *   - currentJobId is updated under the mutex; read by UI for display only.
 */
class Printer {
public:
    // ── Identity ──────────────────────────────────────────────────────────────

    int         printerId;        ///< 1–5 (matches displayed name "Printer-N")
    std::string name;             ///< Display name: "Printer-1" … "Printer-5"

    // ── Mutable State (protected by spoolerMutex where appropriate) ───────────

    PrinterStatus status;         ///< Current operational state
    std::string   currentJobId;   ///< Job ID of the document being printed (empty if idle)
    std::string   currentJobName; ///< Document name (for display without heap lookup)

    // ── Atomic Progress (safe to read from any thread) ────────────────────────

    std::atomic<int> pagesCompleted; ///< Pages printed so far in the current job
    std::atomic<int> totalPages;     ///< Total pages in the current job (0 if idle)

    // ── Statistics ────────────────────────────────────────────────────────────

    int jobsCompleted;            ///< Total jobs finished this session

    // ── Configuration ─────────────────────────────────────────────────────────

    double pagesPerSecond;        ///< Printing speed at 1x multiplier

    // ── Constructor ──────────────────────────────────────────────────────────

    explicit Printer(int id, double speed = 2.0)
        : printerId(id),
          name("Printer-" + std::to_string(id)),
          status(PrinterStatus::IDLE),
          pagesCompleted(0),
          totalPages(0),
          jobsCompleted(0),
          pagesPerSecond(speed) {}

    // Non-copyable (atomics cannot be copied)
    Printer(const Printer&) = delete;
    Printer& operator=(const Printer&) = delete;

    // Movable
    Printer(Printer&&) = default;

    // ── State Transitions ─────────────────────────────────────────────────────

    /**
     * startJob — Called (under the spoolerMutex) when a job is assigned.
     * Resets progress counters and updates display fields.
     */
    void startJob(const std::string& jobId, const std::string& docName, int pages) {
        currentJobId   = jobId;
        currentJobName = docName;
        status         = PrinterStatus::PRINTING;
        pagesCompleted.store(0, std::memory_order_relaxed);
        totalPages.store(pages, std::memory_order_relaxed);
    }

    /**
     * completeJob — Called (under the spoolerMutex) when printing finishes.
     * Increments the session counter and clears job tracking fields.
     */
    void completeJob() {
        ++jobsCompleted;
        currentJobId.clear();
        currentJobName.clear();
        // If set OFFLINE while printing, stay OFFLINE. Otherwise go IDLE.
        if (status != PrinterStatus::OFFLINE) {
            status = PrinterStatus::IDLE;
        }
        pagesCompleted.store(0, std::memory_order_relaxed);
        totalPages.store(0, std::memory_order_relaxed);
    }

    /** Sets the printer offline (ADMIN only). Won't interrupt a running job. */
    void setOffline() {
        // Only transition if currently IDLE (running jobs finish naturally)
        if (status == PrinterStatus::IDLE) {
            status = PrinterStatus::OFFLINE;
        }
    }

    /** Brings the printer back online (ADMIN only). */
    void setOnline() {
        if (status == PrinterStatus::OFFLINE) {
            status = PrinterStatus::IDLE;
        }
    }

    // ── Progress Query ───────────────────────────────────────────────────────

    /**
     * getProgressPercent — Returns print progress as 0–100 integer.
     * Safe to call from any thread (uses atomic loads).
     */
    int getProgressPercent() const {
        int total = totalPages.load(std::memory_order_relaxed);
        if (total <= 0) return 0;
        int done = pagesCompleted.load(std::memory_order_relaxed);
        return static_cast<int>((done * 100) / total);
    }

    /**
     * isAvailable — Returns true if the printer can accept a new job.
     * A printer is available only when IDLE (not PRINTING, not OFFLINE).
     */
    bool isAvailable() const {
        return status == PrinterStatus::IDLE;
    }
};
