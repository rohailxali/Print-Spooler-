/**
 * main.cpp — Application entry point for the Advanced Print Spooler Simulator.
 *
 * Responsibilities:
 *   1. Platform setup (Windows UTF-8 console, ANSI escape codes)
 *   2. Directory initialization (ensure data/ exists)
 *   3. Service instantiation in the correct dependency order
 *   4. First-run banner display (if default admin was auto-created)
 *   5. Signal handler registration for graceful Ctrl+C shutdown
 *   6. TUI launch (blocks until user exits)
 *   7. Final flush / cleanup
 *
 * All business logic is in the service layer. This file contains NO
 * business logic — only wiring and lifecycle management.
 */

#include "service/SpoolerService.h"
#include "service/AuthService.h"
#include "service/AuditService.h"
#include "storage/FileManager.h"
#include "ui/TUIRenderer.h"

#include <iostream>
#include <string>
#include <csignal>
#include <cstdlib>
#include <atomic>

// ── Windows-specific Console Setup ────────────────────────────────────────────
#ifdef _WIN32
#  include <windows.h>
static void setupWindowsConsole() {
    // Enable UTF-8 code page for proper Unicode display
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    // Enable ANSI/VT escape sequence processing (Windows 10 1511+)
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != INVALID_HANDLE_VALUE) {
        DWORD dwMode = 0;
        GetConsoleMode(hOut, &dwMode);
        SetConsoleMode(hOut, dwMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    // Set a reasonable console window title
    SetConsoleTitleA("Advanced Print Spooler Simulator v1.0");
}
#else
static void setupWindowsConsole() { /* no-op on non-Windows */ }
#endif

// ── Global Signal Handling for Graceful Shutdown ──────────────────────────────

namespace {
    // Pointer to the active SpoolerService — used by the signal handler.
    // A raw pointer is intentional here: signal handlers cannot safely use
    // smart pointers due to async-signal-safety constraints.
    SpoolerService* g_spoolerPtr  = nullptr;
    AuthService*    g_authPtr     = nullptr;
    std::atomic<bool> g_shutdownRequested(false);
}

/**
 * signalHandler — Called on SIGINT (Ctrl+C) or SIGTERM.
 * Performs a graceful shutdown: flushes state to disk, joins threads.
 * Async-signal-safe: only sets a flag; the actual shutdown is in main().
 */
static void signalHandler(int /*signal*/) {
    g_shutdownRequested.store(true);
    // If the TUI is not active (e.g., error during startup), force exit
    if (g_spoolerPtr != nullptr) {
        std::string user = g_authPtr ? g_authPtr->getCurrentUsername() : "system";
        try {
            g_spoolerPtr->shutdown(user);
        } catch (...) {}
    }
    std::exit(0); // NOLINT: intentional in signal handler
}

// ── First-Run Banner ───────────────────────────────────────────────────────────

static void printFirstRunBanner(const std::string& user, const std::string& pass) {
    std::cout << "\n";
    std::cout << "  ╔══════════════════════════════════════════════════╗\n";
    std::cout << "  ║   FIRST RUN — DEFAULT ADMIN CREDENTIALS CREATED  ║\n";
    std::cout << "  ╠══════════════════════════════════════════════════╣\n";
    std::cout << "  ║   Username : " << user << std::string(36 - user.size(), ' ') << "║\n";
    std::cout << "  ║   Password : " << pass << std::string(36 - pass.size(), ' ') << "║\n";
    std::cout << "  ║                                                  ║\n";
    std::cout << "  ║   CHANGE THIS PASSWORD AFTER FIRST LOGIN!        ║\n";
    std::cout << "  ╚══════════════════════════════════════════════════╝\n";
    std::cout << "\n  Press Enter to launch the UI...\n";
    std::cin.get();
}

// ── main() ───────────────────────────────────────────────────────────────────

int main() {
    // ── 1. Platform setup ─────────────────────────────────────────────────────
    setupWindowsConsole();

    // ── 2. Ensure data directory exists ──────────────────────────────────────
    const std::string DATA_DIR  = "data";
    const std::string STATE_FILE = DATA_DIR + "/spooler_state.dat";
    const std::string USERS_FILE = DATA_DIR + "/users.dat";
    const std::string AUDIT_FILE = DATA_DIR + "/audit_log.txt";

    FileManager::ensureDirectory(DATA_DIR);

    // ── 3. Instantiate services (dependency order: bottom-up) ─────────────────
    AuditService   auditService;
    AuthService    authService(USERS_FILE);
    SpoolerService spoolerService(STATE_FILE, auditService, 1.0 /* normal speed */);

    // Expose to signal handler
    g_spoolerPtr = &spoolerService;
    g_authPtr    = &authService;

    // ── 4. Register signal handlers ───────────────────────────────────────────
    std::signal(SIGINT,  signalHandler);
    std::signal(SIGTERM, signalHandler);

    // ── 5. Load user accounts ─────────────────────────────────────────────────
    bool usersFileExisted = authService.loadUsers();

    // Show first-run credentials banner if this is a fresh install
    if (!usersFileExisted || authService.wasFirstRun()) {
        printFirstRunBanner(AuthService::DEFAULT_ADMIN_USER,
                             AuthService::DEFAULT_ADMIN_PASS);
    }

    // Log the session start in audit (before UI opens)
    auditService.log(AuditEventType::SESSION_STARTED,
                     "", "Application launched", "system");

    // ── 6. Launch TUI (blocks until user exits) ───────────────────────────────
    try {
        TUIRenderer ui(spoolerService, authService, auditService, DATA_DIR);
        ui.run();
    } catch (const std::exception& ex) {
        // If the TUI crashes, attempt a graceful state flush before exiting
        std::cerr << "\n[FATAL] TUI error: " << ex.what() << "\n";
        try {
            if (authService.isLoggedIn()) {
                spoolerService.shutdown(authService.getCurrentUsername());
            }
        } catch (...) {}
        return 1;
    }

    // ── 7. Final shutdown (if not already triggered by logout/signal) ──────────
    // The TUI's Logout button calls spoolerService.shutdown() internally.
    // This is a safety net for abnormal exit paths.
    if (g_shutdownRequested.load() == false && authService.isLoggedIn()) {
        spoolerService.shutdown(authService.getCurrentUsername());
    }

    auditService.log(AuditEventType::SESSION_ENDED,
                     "", "Application exited cleanly", "system");

    // Final audit log export
    auditService.exportToFile(AUDIT_FILE);

    return 0;
}
