/**
 * service/AuthService.cpp — Implementation of user authentication and persistence.
 */

#include "service/AuthService.h"

#include <fstream>
#include <sstream>
#include <algorithm>

// ── Constructor ──────────────────────────────────────────────────────────────

AuthService::AuthService(const std::string& usersFilePath)
    : usersFilePath_(usersFilePath),
      currentUser_(nullptr),
      firstRun_(false) {}

// ── Authentication ────────────────────────────────────────────────────────────

bool AuthService::login(const std::string& username, const std::string& password) {
    User* user = findUser(username);
    if (user == nullptr) return false;

    // Hash the supplied plaintext and compare against stored hash
    if (!user->verifyPassword(password)) return false;

    currentUser_ = user;
    return true;
}

void AuthService::logout() {
    currentUser_ = nullptr;
}

bool AuthService::signup(const std::string& username,
                         const std::string& password,
                         UserRole role,
                         std::string& errorMsg)
{
    // Validate inputs
    if (username.empty()) {
        errorMsg = "Username cannot be empty.";
        return false;
    }
    if (password.length() < 4) {
        errorMsg = "Password must be at least 4 characters.";
        return false;
    }
    // Check for pipe character (used as field delimiter in storage)
    if (username.find('|') != std::string::npos) {
        errorMsg = "Username may not contain the '|' character.";
        return false;
    }

    // Check for duplicate username
    if (findUser(username) != nullptr) {
        errorMsg = "Username '" + username + "' is already taken.";
        return false;
    }

    // Create and store the new user
    users_.emplace_back(username, hashPassword(password), role);
    saveUsers();
    errorMsg.clear();
    return true;
}

// ── Session Queries ───────────────────────────────────────────────────────────

const User* AuthService::getCurrentUser() const {
    return currentUser_;
}

bool AuthService::isLoggedIn() const {
    return currentUser_ != nullptr;
}

bool AuthService::isAdmin() const {
    return currentUser_ != nullptr && currentUser_->isAdmin();
}

std::string AuthService::getCurrentUsername() const {
    if (currentUser_ == nullptr) return "Guest";
    return currentUser_->username;
}

std::vector<User> AuthService::getAllUsers() const {
    return users_; // Return a copy (safe for display)
}

// ── Persistence ───────────────────────────────────────────────────────────────

bool AuthService::loadUsers() {
    users_.clear();
    currentUser_ = nullptr;

    std::ifstream file(usersFilePath_);
    if (!file.is_open()) {
        // File doesn't exist — first run. Create default admin.
        firstRun_ = true;
        User admin(DEFAULT_ADMIN_USER,
                   hashPassword(DEFAULT_ADMIN_PASS),
                   UserRole::ADMIN);
        users_.push_back(admin);
        saveUsers();
        return false; // Indicates first run to caller
    }

    firstRun_ = false;
    std::string line;
    while (std::getline(file, line)) {
        // Skip empty lines and comment lines (starting with '#')
        if (line.empty() || line[0] == '#') continue;

        User user;
        if (User::deserialize(line, user)) {
            users_.push_back(user);
        }
    }

    // Safety net: if file was empty/corrupt, recreate default admin
    if (users_.empty()) {
        firstRun_ = true;
        users_.emplace_back(DEFAULT_ADMIN_USER,
                            hashPassword(DEFAULT_ADMIN_PASS),
                            UserRole::ADMIN);
        saveUsers();
        return false;
    }

    return true;
}

void AuthService::saveUsers() const {
    std::ofstream file(usersFilePath_, std::ios::out | std::ios::trunc);
    if (!file.is_open()) return;

    file << "# Print Spooler — User Database\n";
    file << "# Format: username|hashedPassword|role\n";
    for (const auto& user : users_) {
        file << user.serialize() << "\n";
    }
}

bool AuthService::wasFirstRun() const {
    return firstRun_;
}

// ── Private Helpers ───────────────────────────────────────────────────────────

User* AuthService::findUser(const std::string& username) {
    for (auto& user : users_) {
        if (user.username == username) return &user;
    }
    return nullptr;
}
