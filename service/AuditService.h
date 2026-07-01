#pragma once
/**
 * service/AuditService.h — In-memory audit log with optional file export.
 *
 * Records every significant system event with a timestamp, event type,
 * associated job ID, detail message, and the acting username.
 *
 * Storage: std::deque<LogEntry> — O(1) front/back access, efficient for
 * capped-size operation (oldest entries can be popped from the front).
 *
 * This class is NOT thread-safe on its own — callers must hold any necessary
 * external mutex before invoking log(). SpoolerService logs events under
 * its spoolerMutex_, so the audit log is always written under a lock.
 */

#include <string>
#include <deque>
#include <vector>

// ── Event Type Enumeration ───────────────────────────────────────────────────

enum class AuditEventType {
    JOB_ADDED,
    JOB_CANCELED,
    JOB_UPDATED,
    JOB_DELAYED,
    JOB_RESTORED,
    JOB_STARTED_PRINTING,
    JOB_COMPLETED,
    PRINTER_STATUS_CHANGED,
    USER_LOGIN,
    USER_LOGOUT,
    SESSION_STARTED,
    SESSION_ENDED
};

/** Returns a short uppercase label for log display / export. */
inline std::string auditEventToString(AuditEventType e) {
    switch (e) {
        case AuditEventType::JOB_ADDED:              return "JOB_ADDED";
        case AuditEventType::JOB_CANCELED:           return "JOB_CANCELED";
        case AuditEventType::JOB_UPDATED:            return "JOB_UPDATED";
        case AuditEventType::JOB_DELAYED:            return "JOB_DELAYED";
        case AuditEventType::JOB_RESTORED:           return "JOB_RESTORED";
        case AuditEventType::JOB_STARTED_PRINTING:   return "JOB_STARTED_PRINTING";
        case AuditEventType::JOB_COMPLETED:          return "JOB_COMPLETED";
        case AuditEventType::PRINTER_STATUS_CHANGED: return "PRINTER_STATUS_CHANGED";
        case AuditEventType::USER_LOGIN:             return "USER_LOGIN";
        case AuditEventType::USER_LOGOUT:            return "USER_LOGOUT";
        case AuditEventType::SESSION_STARTED:        return "SESSION_STARTED";
        case AuditEventType::SESSION_ENDED:          return "SESSION_ENDED";
        default:                                     return "UNKNOWN";
    }
}

// ── Log Entry Struct ─────────────────────────────────────────────────────────

/** A single immutable audit log record. */
struct LogEntry {
    std::string timestamp;  ///< "HH:MM:SS" when the event occurred
    AuditEventType type;    ///< Category of event
    std::string jobId;      ///< Associated job ID, or empty string if N/A
    std::string details;    ///< Human-readable event description
    std::string username;   ///< Username of the actor

    /** Formats the entry as a single log line for display or file export. */
    std::string format() const {
        std::string line = "[" + timestamp + "] ";
        line += auditEventToString(type);
        if (!jobId.empty())    line += " | " + jobId;
        if (!details.empty())  line += " | " + details;
        if (!username.empty()) line += " | " + username;
        return line;
    }
};

// ── AuditService Class ───────────────────────────────────────────────────────

/**
 * AuditService — Records, stores, and exports system audit events.
 *
 * Capacity: capped at MAX_ENTRIES (default 2000). When full, the oldest
 * entry is discarded to make room (circular/deque behaviour).
 */
class AuditService {
public:
    /** Maximum number of in-memory log entries retained. */
    static constexpr int MAX_ENTRIES = 2000;

    AuditService() = default;

    // Non-copyable
    AuditService(const AuditService&) = delete;
    AuditService& operator=(const AuditService&) = delete;

    /**
     * log — Appends a new audit event to the in-memory log.
     *
     * If the log is at capacity, the oldest entry is dropped from the front
     * (circular buffer semantic using deque).
     *
     * @param type      Category of the event
     * @param jobId     Associated job ID (empty string if not applicable)
     * @param details   Human-readable description
     * @param username  The user responsible for the action
     */
    void log(AuditEventType type,
             const std::string& jobId,
             const std::string& details,
             const std::string& username);

    /**
     * getLogs — Returns a copy of all current log entries (newest last).
     * The copy is safe to read from the UI thread without holding a lock,
     * as long as the caller snapshots it while holding spoolerMutex_.
     */
    std::vector<LogEntry> getLogs() const;

    /**
     * exportToFile — Writes all log entries to the given file path.
     * Overwrites the file if it already exists.
     * @return true on success.
     */
    bool exportToFile(const std::string& path) const;

    /** Returns the number of stored log entries. */
    int getCount() const;

    /** Removes all entries from the log. */
    void clear();

private:
    std::deque<LogEntry> entries_; ///< In-memory log storage (front = oldest)
};
