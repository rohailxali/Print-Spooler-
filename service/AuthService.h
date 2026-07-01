#pragma once
/**
 * service/AuthService.h — User authentication and session management.
 *
 * Handles: login, logout, signup, password hashing, role enforcement,
 * and persistent storage of user accounts in data/users.dat.
 *
 * User records are stored one-per-line in pipe-delimited format:
 *   username|hashedPassword|role
 *
 * On first run (no users.dat), a default admin account is auto-created
 * and the credentials are displayed clearly to the operator.
 *
 * Thread Safety: AuthService is accessed only from the main thread
 * (login/logout happen in the UI before printer threads start).
 * No mutex is needed here.
 */

#include "model/User.h"
#include <string>
#include <vector>
#include <memory>

class AuthService {
public:
    // Default credentials for the auto-generated first-run admin account
    static constexpr const char* DEFAULT_ADMIN_USER = "admin";
    static constexpr const char* DEFAULT_ADMIN_PASS = "admin123";

    /**
     * @param usersFilePath  Path to the persistent user store file (users.dat).
     */
    explicit AuthService(const std::string& usersFilePath);

    // Non-copyable
    AuthService(const AuthService&) = delete;
    AuthService& operator=(const AuthService&) = delete;

    // ── Authentication ────────────────────────────────────────────────────────

    /**
     * login — Validates credentials and starts a session.
     *
     * @param username  Plaintext username
     * @param password  Plaintext password (hashed internally before comparison)
     * @return true if credentials match a stored user; false otherwise.
     */
    bool login(const std::string& username, const std::string& password);

    /**
     * logout — Ends the current session.
     * Sets currentUser_ to nullptr.
     */
    void logout();

    /**
     * signup — Creates a new user account and persists it.
     *
     * @param username  Desired username (must be unique)
     * @param password  Plaintext password (will be hashed before storage)
     * @param role      Privilege level for the new account
     * @param errorMsg  Populated with a description if signup fails
     * @return true on success; false if username is taken or inputs are invalid.
     */
    bool signup(const std::string& username,
                const std::string& password,
                UserRole role,
                std::string& errorMsg);

    // ── Session Queries ───────────────────────────────────────────────────────

    /** Returns a pointer to the currently logged-in user, or nullptr if not logged in. */
    const User* getCurrentUser() const;

    /** Returns true if a user is currently logged in. */
    bool isLoggedIn() const;

    /** Returns true if the current user has ADMIN role. */
    bool isAdmin() const;

    /** Returns the username of the current session, or "Guest" if not logged in. */
    std::string getCurrentUsername() const;

    // ── User Management (ADMIN only — enforced by caller) ────────────────────

    /**
     * getAllUsers — Returns a copy of all stored user records.
     * The caller is responsible for ensuring only ADMINs invoke this.
     */
    std::vector<User> getAllUsers() const;

    // ── Persistence ───────────────────────────────────────────────────────────

    /**
     * loadUsers — Reads users.dat and populates the in-memory user list.
     * If the file does not exist, creates a default admin account.
     * @return true if file was read; false if created from scratch.
     */
    bool loadUsers();

    /**
     * saveUsers — Serializes all users to users.dat.
     * Called after every account creation.
     */
    void saveUsers() const;

    /**
     * wasFirstRun — Returns true if this session was the very first run
     * (no users.dat existed) and a default admin was auto-created.
     * Used by main() to display the temporary credentials banner.
     */
    bool wasFirstRun() const;

private:
    std::string       usersFilePath_; ///< Absolute path to users.dat
    std::vector<User> users_;         ///< In-memory user list
    User*             currentUser_;   ///< Pointer into users_ (null if not logged in)
    bool              firstRun_;      ///< True if users.dat didn't exist on startup

    /**
     * findUser — Locates a user by username.
     * @return Pointer into users_ vector, or nullptr if not found.
     */
    User* findUser(const std::string& username);
};
