#pragma once
/**
 * model/User.h — User account model with role-based access control.
 *
 * Supports two roles:
 *   USER  – can add jobs, view queue, cancel own jobs, view audit log.
 *   ADMIN – full system control, including printer management.
 *
 * Passwords are stored as FNV-1a 32-bit hashes (as hex strings) to avoid
 * storing plaintext. FNV-1a is deterministic, fast, and non-trivial for
 * a semester project context.
 */

#include <string>
#include <cstdint>

// ── Role Enumeration ─────────────────────────────────────────────────────────

/** Defines the privilege level of a system user. */
enum class UserRole {
    USER,   ///< Regular user — limited operations
    ADMIN   ///< Administrator — full system control
};

/** Converts a UserRole to its display string. */
inline std::string roleToString(UserRole role) {
    return (role == UserRole::ADMIN) ? "ADMIN" : "USER";
}

/** Parses a UserRole from its stored string representation. */
inline UserRole roleFromString(const std::string& s) {
    return (s == "ADMIN") ? UserRole::ADMIN : UserRole::USER;
}

// ── Password Hashing ─────────────────────────────────────────────────────────

/**
 * hashPassword — Computes an FNV-1a 32-bit hash of a password string.
 *
 * FNV-1a (Fowler–Noll–Vo) algorithm:
 *   hash = FNV_OFFSET_BASIS
 *   for each byte b in input:
 *       hash = hash XOR b
 *       hash = hash * FNV_PRIME
 *
 * The result is returned as an 8-character hex string (e.g., "8a3f12bc").
 * A salt prefix is prepended to the password before hashing to make
 * rainbow-table attacks impractical for this context.
 *
 * @param password  Plaintext password
 * @return          8-character lowercase hex string of the hash
 */
inline std::string hashPassword(const std::string& password) {
    constexpr uint32_t FNV_PRIME        = 16777619u;
    constexpr uint32_t FNV_OFFSET_BASIS = 2166136261u;
    // Domain-specific salt — prepended to all passwords
    const std::string salted = "PrintSpooler$2024:" + password;

    uint32_t hash = FNV_OFFSET_BASIS;
    for (unsigned char c : salted) {
        hash ^= static_cast<uint32_t>(c);
        hash *= FNV_PRIME;
    }

    // Convert to 8-char hex string
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%08x", hash);
    return std::string(buf);
}

// ── User Struct ──────────────────────────────────────────────────────────────

/**
 * User — Represents an authenticated system account.
 *
 * Instances are stored in users.dat (one per line, pipe-delimited):
 *   username|hashedPassword|role
 */
struct User {
    std::string username;        ///< Unique login name (case-sensitive)
    std::string hashedPassword;  ///< FNV-1a hash of the salted password (hex)
    UserRole    role;            ///< Privilege level

    User() : role(UserRole::USER) {}

    User(const std::string& uname, const std::string& hpwd, UserRole r)
        : username(uname), hashedPassword(hpwd), role(r) {}

    /** Returns true if this user has administrator privileges. */
    bool isAdmin() const { return role == UserRole::ADMIN; }

    /** Checks whether the supplied plaintext password matches this user's hash. */
    bool verifyPassword(const std::string& plaintext) const {
        return hashPassword(plaintext) == hashedPassword;
    }

    /** Serializes to the pipe-delimited storage format. */
    std::string serialize() const {
        return username + "|" + hashedPassword + "|" + roleToString(role);
    }

    /**
     * Deserializes from the pipe-delimited storage format.
     * Returns false if the line is malformed.
     */
    static bool deserialize(const std::string& line, User& out) {
        auto p1 = line.find('|');
        if (p1 == std::string::npos) return false;
        auto p2 = line.find('|', p1 + 1);
        if (p2 == std::string::npos) return false;

        out.username       = line.substr(0, p1);
        out.hashedPassword = line.substr(p1 + 1, p2 - p1 - 1);
        out.role           = roleFromString(line.substr(p2 + 1));
        return !out.username.empty() && !out.hashedPassword.empty();
    }
};
