#pragma once
/**
 * storage/FileManager.h — Persistence layer for queue state, users, and audit log.
 *
 * Responsibility: Read/write structured plain-text files only.
 * NO business logic. NO data structure operations. Pure I/O.
 *
 * FILE SCHEMAS
 * ─────────────────────────────────────────────────────────────────────────────
 *
 * spooler_state.dat (Job Queue State):
 *   Line 1: NEXT_JOB_ID=<integer>   (counter for persistent unique IDs)
 *   Line 2+: One serialized PrintJob per line (pipe-delimited, see PrintJob::serialize())
 *   Lines starting with '#' are comments.
 *
 * users.dat (User Accounts):
 *   One serialized User per line (pipe-delimited, see User::serialize())
 *   Lines starting with '#' are comments.
 *
 * audit_log.txt (Exported Audit Log):
 *   Human-readable, one formatted LogEntry per line.
 *   Lines starting with '#' are header/comment lines.
 *
 * ─────────────────────────────────────────────────────────────────────────────
 */

#include "model/PrintJob.h"
#include "model/User.h"
#include "service/AuditService.h"

#include <string>
#include <vector>
#include <memory>

class FileManager {
public:
    // ── Queue State ───────────────────────────────────────────────────────────

    /**
     * saveQueueState — Serializes all provided jobs and the next-ID counter
     * to the state file.
     *
     * @param jobs      All jobs to persist (all statuses; canceled jobs excluded
     *                  because they are not passed in by SpoolerService)
     * @param nextId    The current atomic ID counter value
     * @param path      Destination file path
     * @return true on success.
     */
    static bool saveQueueState(const std::vector<std::shared_ptr<PrintJob>>& jobs,
                                int nextId,
                                const std::string& path);

    /**
     * loadQueueState — Reads and deserializes jobs from the state file.
     *
     * @param path      Source file path
     * @param nextId    [out] The saved next-ID counter (set by this function)
     * @return Vector of deserialized PrintJob objects (empty if file missing/corrupt).
     *         Malformed lines are silently skipped; valid lines are loaded.
     */
    static std::vector<std::shared_ptr<PrintJob>> loadQueueState(
        const std::string& path, int& nextId);

    // ── Audit Log ─────────────────────────────────────────────────────────────

    /**
     * saveAuditLog — Writes all log entries to the audit log file.
     * @return true on success.
     */
    static bool saveAuditLog(const std::vector<LogEntry>& logs,
                              const std::string& path);

    // ── Utility ───────────────────────────────────────────────────────────────

    /**
     * fileExists — Returns true if the given path points to an existing file.
     */
    static bool fileExists(const std::string& path);

    /**
     * ensureDirectory — Creates all parent directories for a file path if needed.
     * Uses platform-appropriate system calls.
     * @return true if directory exists or was successfully created.
     */
    static bool ensureDirectory(const std::string& dirPath);
};
