/**
 * storage/FileManager.cpp — Persistence layer implementation.
 *
 * All file operations use standard C++ streams (std::fstream).
 * No external libraries are used.
 */

#include "storage/FileManager.h"

#include <fstream>
#include <sstream>
#include <iostream>

#ifdef _WIN32
#  include <windows.h>
#  include <sys/stat.h>
#else
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <cerrno>
#endif

// ── Queue State ───────────────────────────────────────────────────────────────

bool FileManager::saveQueueState(const std::vector<std::shared_ptr<PrintJob>>& jobs,
                                  int nextId,
                                  const std::string& path)
{
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) return false;

    // Write file header with metadata
    out << "# Advanced Print Spooler — Queue State\n";
    out << "# Format: pipe-delimited PrintJob records\n";
    out << "NEXT_JOB_ID=" << nextId << "\n";

    for (const auto& job : jobs) {
        if (!job) continue;
        // Persist all non-canceled jobs. Canceled jobs are excluded by the caller.
        out << job->serialize() << "\n";
    }

    return out.good();
}

std::vector<std::shared_ptr<PrintJob>> FileManager::loadQueueState(
    const std::string& path, int& nextId)
{
    std::vector<std::shared_ptr<PrintJob>> jobs;
    nextId = 1; // Default if not found in file

    std::ifstream in(path);
    if (!in.is_open()) {
        return jobs; // File doesn't exist — return empty list (fresh start)
    }

    std::string line;
    while (std::getline(in, line)) {
        // Skip empty lines and comment lines
        if (line.empty() || line[0] == '#') continue;

        // Parse the NEXT_JOB_ID metadata line
        if (line.rfind("NEXT_JOB_ID=", 0) == 0) {
            try {
                nextId = std::stoi(line.substr(12));
            } catch (...) {
                nextId = 1; // Corrupt value — reset to 1
            }
            continue;
        }

        // Attempt to deserialize as a PrintJob record
        auto job = PrintJob::deserialize(line);
        if (job != nullptr) {
            jobs.push_back(job);
        }
        // Malformed lines are silently skipped for graceful recovery
    }

    return jobs;
}

// ── Audit Log ─────────────────────────────────────────────────────────────────

bool FileManager::saveAuditLog(const std::vector<LogEntry>& logs,
                                const std::string& path)
{
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) return false;

    out << "# Advanced Print Spooler — Audit Log\n";
    out << "# Format: [HH:MM:SS] EVENT_TYPE | JobID | Details | User\n";
    out << "# Generated on session exit.\n";

    for (const auto& entry : logs) {
        out << entry.format() << "\n";
    }

    return out.good();
}

// ── Utility ───────────────────────────────────────────────────────────────────

bool FileManager::fileExists(const std::string& path) {
    std::ifstream f(path);
    return f.good();
}

bool FileManager::ensureDirectory(const std::string& dirPath) {
#ifdef _WIN32
    // On Windows, use CreateDirectoryA (creates one level only)
    BOOL result = CreateDirectoryA(dirPath.c_str(), nullptr);
    if (result || GetLastError() == ERROR_ALREADY_EXISTS) {
        return true;
    }
    return false;
#else
    // POSIX: mkdir with full permissions
    int result = mkdir(dirPath.c_str(), 0755);
    return (result == 0 || errno == EEXIST);
#endif
}
