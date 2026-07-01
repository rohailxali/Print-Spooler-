#pragma once
/**
 * model/PrintJob.h — Core print job data model.
 *
 * A PrintJob travels through a strict state machine:
 *
 *   SUBMITTED → QUEUED → PRINTING → COMPLETED
 *                   ↓
 *               DELAYED (skipped by printers; not in the heap)
 *                   ↓
 *               QUEUED  (restored by user/admin)
 *               CANCELED (terminal — removed from heap and index)
 *
 * Every state transition is timestamped. All heap/hashmap containers hold
 * shared_ptr<PrintJob> to allow safe shared ownership with no dangling refs.
 */

#include <string>
#include <memory>
#include <chrono>
#include <ctime>
#include <sstream>
#include <iomanip>
#include <vector>

// ── Job Status Enum ──────────────────────────────────────────────────────────

/**
 * JobStatus — Every valid state a print job can be in.
 * The printer thread reads this to decide whether to process a job.
 */
enum class JobStatus {
    SUBMITTED,  ///< Just created; not yet in the heap
    QUEUED,     ///< In the heap; waiting for a printer
    PRINTING,   ///< Currently being printed by an assigned printer
    DELAYED,    ///< Paused by user; removed from heap until restored
    COMPLETED,  ///< Successfully printed; historical record
    CANCELED    ///< Removed from system; not accessible via index
};

/** Returns a short display label for a job status. */
inline std::string statusToString(JobStatus s) {
    switch (s) {
        case JobStatus::SUBMITTED:  return "Submitted";
        case JobStatus::QUEUED:     return "Queued";
        case JobStatus::PRINTING:   return "Printing";
        case JobStatus::DELAYED:    return "Delayed";
        case JobStatus::COMPLETED:  return "Completed";
        case JobStatus::CANCELED:   return "Canceled";
        default:                    return "Unknown";
    }
}

/** Parses a JobStatus from its string label. */
inline JobStatus statusFromString(const std::string& s) {
    if (s == "Submitted")  return JobStatus::SUBMITTED;
    if (s == "Queued")     return JobStatus::QUEUED;
    if (s == "Printing")   return JobStatus::PRINTING;
    if (s == "Delayed")    return JobStatus::DELAYED;
    if (s == "Completed")  return JobStatus::COMPLETED;
    if (s == "Canceled")   return JobStatus::CANCELED;
    return JobStatus::QUEUED; // default fallback
}

// ── Timestamp Utility ────────────────────────────────────────────────────────

/**
 * Returns the current wall-clock time formatted as "HH:MM:SS".
 * Used for all state-transition timestamps.
 */
inline std::string currentTimestamp() {
    auto now    = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    return std::string(buf);
}

// ── PrintJob Class ───────────────────────────────────────────────────────────

/**
 * PrintJob — Models a single document queued for printing.
 *
 * Objects are always allocated on the heap and owned via shared_ptr.
 * The SpoolerService is the primary owner; UI components observe via weak_ptr.
 */
class PrintJob {
public:
    // ── Fields ────────────────────────────────────────────────────────────────

    std::string jobId;           ///< Unique ID, format: "JOB-XXXX"
    std::string documentName;    ///< Human-readable document title
    int         pages;           ///< Total pages in document
    int         priority;        ///< 1 (highest) – 5 (lowest)
    JobStatus   status;          ///< Current lifecycle state
    std::string submittedAt;     ///< Timestamp when job was submitted (HH:MM:SS)
    std::string lastUpdatedAt;   ///< Timestamp of most recent state change
    int         assignedPrinter; ///< Printer ID (1-5), or -1 if unassigned
    std::string delayReason;     ///< Non-empty only when status == DELAYED
    std::string submittedBy;     ///< Username of the submitting user

    // ── Constructor ──────────────────────────────────────────────────────────

    PrintJob()
        : pages(1), priority(3), status(JobStatus::SUBMITTED),
          assignedPrinter(-1) {}

    PrintJob(const std::string& id, const std::string& docName,
             int numPages, int prio, const std::string& user)
        : jobId(id), documentName(docName), pages(numPages),
          priority(prio), status(JobStatus::SUBMITTED),
          submittedAt(currentTimestamp()), lastUpdatedAt(currentTimestamp()),
          assignedPrinter(-1), submittedBy(user) {}

    // ── State Transition Helpers ─────────────────────────────────────────────

    /** Marks job as QUEUED and stamps the transition time. */
    void markQueued() {
        status        = JobStatus::QUEUED;
        lastUpdatedAt = currentTimestamp();
    }

    /** Marks job as PRINTING on the given printer. */
    void markPrinting(int printerId) {
        status          = JobStatus::PRINTING;
        assignedPrinter = printerId;
        lastUpdatedAt   = currentTimestamp();
    }

    /** Marks job as COMPLETED and clears printer assignment. */
    void markCompleted() {
        status          = JobStatus::COMPLETED;
        assignedPrinter = -1;
        lastUpdatedAt   = currentTimestamp();
    }

    /** Delays the job with a mandatory reason string. */
    void markDelayed(const std::string& reason) {
        status        = JobStatus::DELAYED;
        delayReason   = reason;
        lastUpdatedAt = currentTimestamp();
    }

    /** Restores a delayed job back to QUEUED state. */
    void markRestored() {
        status        = JobStatus::QUEUED;
        delayReason.clear();
        lastUpdatedAt = currentTimestamp();
    }

    /** Marks job as CANCELED. */
    void markCanceled() {
        status        = JobStatus::CANCELED;
        assignedPrinter = -1;
        lastUpdatedAt = currentTimestamp();
    }

    // ── Display Helpers ──────────────────────────────────────────────────────

    /** Returns a single-line summary for console/audit output. */
    std::string toString() const {
        std::ostringstream oss;
        oss << "[" << jobId << "] "
            << documentName
            << " | Pages: " << pages
            << " | Priority: P" << priority
            << " | Status: " << statusToString(status)
            << " | By: " << submittedBy;
        if (!delayReason.empty())
            oss << " | Delay: " << delayReason;
        return oss.str();
    }

    // ── Serialization ─────────────────────────────────────────────────────────

    /**
     * Serialize to a pipe-delimited string for persistent storage.
     * Format:
     *   jobId|documentName|pages|priority|status|submittedAt|lastUpdatedAt
     *   |assignedPrinter|delayReason|submittedBy
     */
    std::string serialize() const {
        std::ostringstream oss;
        oss << jobId             << "|"
            << documentName      << "|"
            << pages             << "|"
            << priority          << "|"
            << statusToString(status) << "|"
            << submittedAt       << "|"
            << lastUpdatedAt     << "|"
            << assignedPrinter   << "|"
            << delayReason       << "|"
            << submittedBy;
        return oss.str();
    }

    /**
     * Deserialize from the pipe-delimited format.
     * Returns nullptr on malformed input (allows graceful recovery).
     */
    static std::shared_ptr<PrintJob> deserialize(const std::string& line) {
        auto split = [](const std::string& s, char delim, int maxParts = -1)
            -> std::vector<std::string>
        {
            std::vector<std::string> parts;
            std::string cur;
            int count = 0;
            for (char c : s) {
                if (c == delim && (maxParts < 0 || count < maxParts - 1)) {
                    parts.push_back(cur);
                    cur.clear();
                    ++count;
                } else {
                    cur += c;
                }
            }
            parts.push_back(cur);
            return parts;
        };

        // Split into exactly 10 fields (last field may contain pipes)
        auto fields = split(line, '|', 10);
        if (fields.size() < 10) return nullptr;

        auto job = std::make_shared<PrintJob>();
        try {
            job->jobId           = fields[0];
            job->documentName    = fields[1];
            job->pages           = std::stoi(fields[2]);
            job->priority        = std::stoi(fields[3]);
            job->status          = statusFromString(fields[4]);
            job->submittedAt     = fields[5];
            job->lastUpdatedAt   = fields[6];
            job->assignedPrinter = std::stoi(fields[7]);
            job->delayReason     = fields[8];
            job->submittedBy     = fields[9];
        } catch (...) {
            return nullptr; // Parse error → skip this record
        }

        // Jobs that were PRINTING when saved become QUEUED on restore
        if (job->status == JobStatus::PRINTING) {
            job->status          = JobStatus::QUEUED;
            job->assignedPrinter = -1;
        }
        return job;
    }
};
