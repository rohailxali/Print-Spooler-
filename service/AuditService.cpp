/**
 * service/AuditService.cpp — Implementation of AuditService.
 */

#include "service/AuditService.h"
#include "model/PrintJob.h"  // For currentTimestamp()

#include <fstream>
#include <vector>

// ── AuditService Methods ─────────────────────────────────────────────────────

void AuditService::log(AuditEventType type,
                       const std::string& jobId,
                       const std::string& details,
                       const std::string& username)
{
    // Enforce capacity: drop oldest entry if at limit
    if (static_cast<int>(entries_.size()) >= MAX_ENTRIES) {
        entries_.pop_front();
    }

    LogEntry entry;
    entry.timestamp = currentTimestamp();
    entry.type      = type;
    entry.jobId     = jobId;
    entry.details   = details;
    entry.username  = username;

    entries_.push_back(std::move(entry));
}

std::vector<LogEntry> AuditService::getLogs() const {
    return std::vector<LogEntry>(entries_.begin(), entries_.end());
}

bool AuditService::exportToFile(const std::string& path) const {
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) return false;

    out << "# Advanced Print Spooler — Audit Log Export\n";
    out << "# Format: [HH:MM:SS] EVENT_TYPE | JobID | Details | User\n";
    out << "# ──────────────────────────────────────────────────────\n";
    for (const auto& entry : entries_) {
        out << entry.format() << "\n";
    }
    return true;
}

int AuditService::getCount() const {
    return static_cast<int>(entries_.size());
}

void AuditService::clear() {
    entries_.clear();
}
