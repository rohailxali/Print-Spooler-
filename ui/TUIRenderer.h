#pragma once
/**
 * ui/TUIRenderer.h — FTXUI-based terminal user interface.
 *
 * Implements a fully interactive, multi-panel terminal UI using the FTXUI
 * library (https://github.com/ArthurSonzogni/FTXUI).
 *
 * PANEL LAYOUT:
 *   ┌──────────────────────────────────────────────────────────────┐
 *   │  ◈ ADVANCED PRINT SPOOLER SIMULATOR v1.0   [user] [role]   │  ← Header
 *   ├─[Dashboard]─[Job Queue]─[Printers]─[Heap View]─[Audit Log]─┤  ← Tab bar
 *   │                                                              │
 *   │   Tab content area (refreshed every 500ms)                  │  ← Main area
 *   │                                                              │
 *   ├──────────────────────────────────────────────────────────────┤
 *   │  Q:5 D:2 P:3 C:8 | Printers: 4/5 | Saved: 15:25:33        │  ← Status bar
 *   └──────────────────────────────────────────────────────────────┘
 *
 * REFRESH:
 *   A background thread posts a custom Event every 500ms to the FTXUI
 *   ScreenInteractive, causing the component to re-render from the latest
 *   SpoolerService state. All SpoolerService reads are brief (snapshot copy).
 *
 * DIALOGS:
 *   Add Job, Cancel Job, Delay Job, Restore Job, Update Priority, and Login
 *   are implemented as modal overlays. Only one modal is shown at a time.
 */

#include "service/SpoolerService.h"
#include "service/AuthService.h"
#include "service/AuditService.h"

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <atomic>
#include <thread>

// ── TUIRenderer Class ─────────────────────────────────────────────────────────

class TUIRenderer {
public:
    /**
     * @param spooler   Shared reference to the spooler service (owned by main).
     * @param auth      Shared reference to the auth service.
     * @param audit     Shared reference to the audit service.
     * @param dataDir   Directory path where data files are stored.
     */
    TUIRenderer(SpoolerService& spooler,
                AuthService&    auth,
                AuditService&   audit,
                const std::string& dataDir);

    ~TUIRenderer();

    // Non-copyable
    TUIRenderer(const TUIRenderer&) = delete;
    TUIRenderer& operator=(const TUIRenderer&) = delete;

    /**
     * run — Enters the FTXUI interactive loop.
     * Blocks until the user exits (Ctrl+C or Logout→Exit).
     * This method starts the UI refresh thread internally.
     */
    void run();

private:
    // ── Service References ───────────────────────────────────────────────────
    SpoolerService& spooler_;
    AuthService&    auth_;
    AuditService&   audit_;
    std::string     dataDir_;

    // ── UI State ─────────────────────────────────────────────────────────────

    /** Which tab is currently selected in the main window. */
    int selectedTab_  = 0;

    /** Which screen is currently shown: 0=Login, 1=Main. */
    int currentScreen_ = 0;

    // ── Dialog State Flags (one at a time) ───────────────────────────────────
    bool showAddDialog_      = false;
    bool showCancelDialog_   = false;
    bool showDelayDialog_    = false;
    bool showRestoreDialog_  = false;
    bool showPriorityDialog_ = false;
    bool showPrinterDialog_  = false;
    bool showSignupDialog_   = false;

    // ── Dialog Input Buffers ─────────────────────────────────────────────────
    std::string inputDocName_;
    std::string inputPages_;
    std::string inputPriority_;
    std::string inputJobId_;
    std::string inputDelayReason_;
    std::string inputNewPriority_;
    std::string inputUsername_;
    std::string inputPassword_;
    std::string inputSignupUser_;
    std::string inputSignupPass_;
    std::string inputSignupRole_;   // "USER" or "ADMIN"
    int         signupRoleIdx_ = 0; // 0=USER, 1=ADMIN

    // ── Status / Feedback Messages ───────────────────────────────────────────
    std::string statusMessage_;   ///< Shown in status bar
    std::string loginError_;      ///< Shown on login screen
    std::string dialogError_;     ///< Shown inside open dialog

    // ── Queue Table Sorting / Filtering ──────────────────────────────────────
    int  sortColumn_     = 3;  // 3 = Priority
    bool sortAscending_  = true;
    int  filterStatus_   = 0;  // 0 = All, 1 = Queued, 2 = Delayed, etc.
    std::string searchId_;

    // ── Printer Dialog State ─────────────────────────────────────────────────
    int selectedPrinterAction_ = 0; // 0=offline, 1=online

    // ── Speed Multiplier ─────────────────────────────────────────────────────
    bool demoMode_ = false; // Toggles 10× speed

    // ── FTXUI Component Builders (return ftxui::Component objects) ────────────

    // These are implemented in TUIRenderer.cpp and return FTXUI components.
    // Declared here only to document structure; actual return types use 'auto'
    // in the .cpp via FTXUI typedefs.

    // void buildLoginScreen();
    // void buildMainWindow();
    // (See .cpp for implementations)
};
