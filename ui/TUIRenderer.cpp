/**
 * ui/TUIRenderer.cpp — FTXUI-powered terminal UI implementation.
 *
 * Implements the complete interactive TUI for the Advanced Print Spooler.
 * Uses FTXUI components, containers, and a 500ms refresh loop for real-time updates.
 */

#include "ui/TUIRenderer.h"

#include "ftxui/component/component.hpp"
#include "ftxui/component/component_base.hpp"
#include "ftxui/component/screen_interactive.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/color.hpp"

#include <algorithm>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <thread>

using namespace ftxui;

// ── Colour Palette (ANSI 256 + RGB via FTXUI) ───────────────────────────────
namespace Palette {
    const Color BRAND_BLUE   = Color::RGB(100, 160, 255);
    const Color BRAND_PURPLE = Color::RGB(160, 100, 255);
    const Color SUCCESS      = Color::RGB( 80, 220, 130);
    const Color WARNING      = Color::RGB(255, 200,  60);
    const Color ERROR_RED    = Color::RGB(255,  80,  80);
    const Color INFO         = Color::RGB( 80, 200, 255);
    const Color MUTED        = Color::RGB(120, 120, 140);
    const Color HEADER_BG    = Color::RGB( 20,  25,  40);
    const Color CARD_BG      = Color::RGB( 28,  33,  52);
}

// ── Helper: Status colour for a job ──────────────────────────────────────────
static Color jobStatusColor(JobStatus s) {
    switch (s) {
        case JobStatus::QUEUED:    return Palette::INFO;
        case JobStatus::PRINTING:  return Palette::SUCCESS;
        case JobStatus::DELAYED:   return Palette::WARNING;
        case JobStatus::COMPLETED: return Color::GrayLight;
        case JobStatus::CANCELED:  return Palette::ERROR_RED;
        default:                   return Color::White;
    }
}

// ── Helper: Status colour for a printer ──────────────────────────────────────
static Color printerStatusColor(PrinterStatus s) {
    switch (s) {
        case PrinterStatus::PRINTING: return Palette::SUCCESS;
        case PrinterStatus::IDLE:     return Palette::INFO;
        case PrinterStatus::OFFLINE:  return Palette::ERROR_RED;
        default:                      return Color::White;
    }
}

// ── Helper: Build an ASCII-art progress bar element ──────────────────────────
static Element progressBar(int percent) {
    percent = std::max(0, std::min(100, percent));
    int filled  = percent / 5;   // 20 chars wide
    int empty   = 20 - filled;
    std::string bar = "[";
    bar += std::string(static_cast<size_t>(filled), '#');
    bar += std::string(static_cast<size_t>(empty),  '-');
    bar += "] " + std::to_string(percent) + "%";
    Color c = (percent >= 80) ? Palette::SUCCESS :
              (percent >= 40) ? Palette::WARNING  : Palette::INFO;
    return text(bar) | color(c);
}

// ── Helper: Truncate string to N chars ────────────────────────────────────────
static std::string trunc(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    return s.substr(0, n - 1) + "…";
}

// ── Helper: Pad / align string ────────────────────────────────────────────────
static std::string padRight(const std::string& s, size_t w) {
    if (s.size() >= w) return s.substr(0, w);
    return s + std::string(w - s.size(), ' ');
}

// ── Constructor / Destructor ─────────────────────────────────────────────────

TUIRenderer::TUIRenderer(SpoolerService& spooler,
                          AuthService&    auth,
                          AuditService&   audit,
                          const std::string& dataDir)
    : spooler_(spooler), auth_(auth), audit_(audit), dataDir_(dataDir)
{}

TUIRenderer::~TUIRenderer() = default;

// ── run() — Main UI Entry Point ───────────────────────────────────────────────

void TUIRenderer::run() {
    auto screen = ScreenInteractive::Fullscreen();

    // ═══════════════════════════════════════════════════════════════════════
    // LOGIN SCREEN
    // ═══════════════════════════════════════════════════════════════════════

    // Input components for the login form
    auto usernameInput = Input(&inputUsername_, "username");
    auto passwordInput = Input(&inputPassword_, "password");
    passwordInput |= CatchEvent([](Event e) {
        // Mask password input — consume non-special characters silently
        // (FTXUI Input component handles masking via option; we use default)
        return false;
    });

    // Configure password masking
    InputOption passOpt;
    passOpt.password = true;
    auto passwordInputMasked = Input(&inputPassword_, "password", passOpt);

    // Signup role toggle
    std::vector<std::string> roleOptions = {"USER", "ADMIN"};
    auto roleToggle = Toggle(&roleOptions, &signupRoleIdx_);

    auto loginButton = Button("  Login  ", [&]() {
        loginError_.clear();
        if (inputUsername_.empty() || inputPassword_.empty()) {
            loginError_ = "Username and password are required.";
            return;
        }
        if (auth_.login(inputUsername_, inputPassword_)) {
            // Successful login — initialize spooler with this user's session
            spooler_.initialize(auth_.getCurrentUsername());
            audit_.log(AuditEventType::USER_LOGIN, "", "Logged in",
                       auth_.getCurrentUsername());
            currentScreen_ = 1; // Switch to main window
            statusMessage_ = "Welcome, " + auth_.getCurrentUsername() + "!";
            inputPassword_.clear();
        } else {
            loginError_ = "Invalid username or password.";
            inputPassword_.clear();
        }
    });

    auto signupButton = Button(" Sign Up ", [&]() {
        showSignupDialog_ = true;
        dialogError_.clear();
        inputSignupUser_.clear();
        inputSignupPass_.clear();
    });

    auto loginForm = Container::Vertical({
        usernameInput,
        passwordInputMasked,
        Container::Horizontal({ loginButton, signupButton })
    });

    // ─── Signup Dialog ────────────────────────────────────────────────────
    auto signupUserInput = Input(&inputSignupUser_, "new username");
    auto signupPassInput = Input(&inputSignupPass_, "new password", passOpt);

    auto signupConfirm = Button(" Create Account ", [&]() {
        std::string err;
        UserRole role = (signupRoleIdx_ == 1) ? UserRole::ADMIN : UserRole::USER;
        if (auth_.signup(inputSignupUser_, inputSignupPass_, role, err)) {
            showSignupDialog_ = false;
            loginError_ = "Account '" + inputSignupUser_ + "' created. Please log in.";
            inputSignupUser_.clear();
            inputSignupPass_.clear();
        } else {
            dialogError_ = err;
        }
    });
    auto signupCancel = Button(" Cancel ", [&]() {
        showSignupDialog_ = false;
        dialogError_.clear();
    });

    auto signupDialog = Container::Vertical({
        signupUserInput,
        signupPassInput,
        roleToggle,
        Container::Horizontal({ signupConfirm, signupCancel })
    });

    auto loginScreenComp = Container::Vertical({ loginForm, signupDialog });

    auto loginScreenRenderer = Renderer(loginScreenComp, [&]() -> Element {
        // ── Main login box ──────────────────────────────────────────────────
        auto brandLine = hbox({
            text("◈ ") | color(Palette::BRAND_BLUE) | bold,
            text("ADVANCED PRINT SPOOLER") | color(Color::White) | bold,
            text("  ") ,
            text("SIMULATOR") | color(Palette::BRAND_PURPLE) | bold,
        });

        auto versionLine = text("          v1.0.0  —  Data Structures Project")
                           | color(Palette::MUTED);

        auto formBox = vbox({
            text("Username") | color(Palette::MUTED),
            usernameInput->Render() | borderLight | color(Palette::INFO),
            separator() | color(Color::GrayDark),
            text("Password") | color(Palette::MUTED),
            passwordInputMasked->Render() | borderLight | color(Palette::INFO),
            separator() | color(Color::GrayDark),
            hbox({
                loginButton->Render() | color(Palette::SUCCESS),
                text("  "),
                signupButton->Render() | color(Palette::BRAND_BLUE),
            }),
        });

        Element errElem = loginError_.empty()
            ? text("") | color(Color::GrayDark)
            : text("⚠  " + loginError_) | color(Palette::ERROR_RED);

        auto loginBox = vbox({
            separator() | color(Palette::BRAND_BLUE),
            brandLine,
            versionLine,
            separator() | color(Palette::BRAND_BLUE),
            text(""),
            formBox,
            text(""),
            errElem,
            text(""),
            separator() | color(Palette::MUTED),
            text("  MinHeap + HashMap | 5 Threads | RBAC") | color(Palette::MUTED),
        }) | borderRounded | color(Palette::BRAND_BLUE);

        Element mainContent = vbox({ loginBox });

        // ── Signup modal overlay ─────────────────────────────────────────────
        if (showSignupDialog_) {
            auto dialogBox = vbox({
                text("Create New Account") | bold | color(Palette::BRAND_BLUE),
                separator(),
                text("Username:") | color(Palette::MUTED),
                signupUserInput->Render() | borderLight,
                text("Password:") | color(Palette::MUTED),
                signupPassInput->Render() | borderLight,
                text("Role:") | color(Palette::MUTED),
                roleToggle->Render(),
                separator(),
                dialogError_.empty() ? text("") :
                    text("⚠  " + dialogError_) | color(Palette::ERROR_RED),
                hbox({
                    signupConfirm->Render() | color(Palette::SUCCESS),
                    text("  "),
                    signupCancel->Render() | color(Palette::ERROR_RED),
                }),
            }) | border | size(WIDTH, EQUAL, 40);

            mainContent = dbox({
                mainContent | dim,
                dialogBox | center,
            });
        }

        return mainContent | center | flex;
    });

    // ═══════════════════════════════════════════════════════════════════════
    // MAIN WINDOW TABS
    // ═══════════════════════════════════════════════════════════════════════

    std::vector<std::string> tabNames = {
        "  Dashboard  ",
        "  Job Queue  ",
        "  Printers   ",
        "  Heap View  ",
        "  Audit Log  "
    };
    auto tabToggle = Toggle(&tabNames, &selectedTab_);

    // ─── Dashboard Tab ────────────────────────────────────────────────────
    auto dashboardRenderer = Renderer([&]() -> Element {
        auto stats = spooler_.getDashboardStats();
        auto printers = spooler_.getPrinters();

        auto statCard = [](const std::string& label, int val, Color c) {
            return vbox({
                text(std::to_string(val)) | color(c) | bold | center,
                text(label) | color(Palette::MUTED) | center,
            }) | borderRounded | size(WIDTH, EQUAL, 14);
        };

        auto statsRow = hbox({
            statCard("QUEUED",    stats.totalQueued,    Palette::INFO),
            statCard("DELAYED",   stats.totalDelayed,   Palette::WARNING),
            statCard("PRINTING",  stats.totalPrinting,  Palette::SUCCESS),
            statCard("COMPLETED", stats.totalCompleted, Color::GrayLight),
            statCard("CANCELED",  stats.totalCanceled,  Palette::ERROR_RED),
        });

        // Printer mini-status
        Elements printerRows;
        for (const auto* p : printers) {
            auto statusBadge = text(" " + printerStatusToString(p->status) + " ")
                               | bgcolor(printerStatusColor(p->status))
                               | color(Color::Black);
            std::string jobInfo = p->status == PrinterStatus::PRINTING
                ? trunc(p->currentJobId + " — " + p->currentJobName, 28)
                : "";
            printerRows.push_back(hbox({
                text(padRight(p->name, 10)) | color(Color::White),
                statusBadge,
                text("  " + jobInfo) | color(Palette::MUTED),
                filler(),
                progressBar(p->getProgressPercent()) | size(WIDTH, EQUAL, 28),
                text("  " + std::to_string(p->jobsCompleted) + " done")
                    | color(Palette::MUTED),
            }));
        }

        auto printerPanel = vbox(printerRows) | borderRounded
                            | color(Palette::BRAND_BLUE);

        auto heapRoot = vbox({
            text("Heap Root (Next to Print)") | bold | color(Palette::BRAND_BLUE),
            separator(),
            text(stats.heapRoot) | color(Palette::SUCCESS) | bold,
        }) | borderRounded | color(Palette::BRAND_PURPLE);

        auto infoPanel = vbox({
            hbox({
                text("Printers Active: ") | color(Palette::MUTED),
                text(std::to_string(stats.activePrinters) + "/" +
                     std::to_string(SpoolerService::NUM_PRINTERS))
                    | color(Palette::SUCCESS) | bold,
            }),
            hbox({
                text("Online Printers: ") | color(Palette::MUTED),
                text(std::to_string(stats.onlinePrinters) + "/" +
                     std::to_string(SpoolerService::NUM_PRINTERS))
                    | color(Palette::INFO) | bold,
            }),
            hbox({
                text("Last Saved:  ") | color(Palette::MUTED),
                text(stats.lastSaved) | color(Palette::WARNING) | bold,
            }),
            hbox({
                text("Speed Mode:  ") | color(Palette::MUTED),
                text(demoMode_ ? "DEMO (10×)" : "Normal (1×)")
                    | color(demoMode_ ? Palette::WARNING : Palette::INFO) | bold,
            }),
            hbox({
                text("Logged in as:") | color(Palette::MUTED),
                text(" " + auth_.getCurrentUsername()
                     + " [" + (auth_.isAdmin() ? "ADMIN" : "USER") + "]")
                    | color(Palette::BRAND_BLUE) | bold,
            }),
        }) | borderRounded | color(Palette::MUTED);

        return vbox({
            text("  ◉  SYSTEM DASHBOARD") | bold | color(Palette::BRAND_BLUE),
            separator(),
            statsRow,
            separator(),
            hbox({
                vbox({ printerPanel }) | flex,
                text("  "),
                vbox({ heapRoot, text(""), infoPanel }),
            }),
        });
    });

    // ─── Job Queue Tab ────────────────────────────────────────────────────
    // Filter options
    std::vector<std::string> filterOpts = {"All","Queued","Delayed","Printing","Completed","Canceled"};
    auto filterToggle = Toggle(&filterOpts, &filterStatus_);

    auto searchInput  = Input(&searchId_, "search by Job ID…");

    // Add Job dialog inputs
    auto addDocInput  = Input(&inputDocName_, "Document name");
    auto addPageInput = Input(&inputPages_,   "Number of pages");
    auto addPrioInput = Input(&inputPriority_,"Priority 1–5");

    auto addJobBtn  = Button(" Add Job ", [&]() {
        showAddDialog_  = true;
        dialogError_.clear();
        inputDocName_.clear(); inputPages_.clear(); inputPriority_.clear();
    });

    auto addConfirm = Button(" Submit ", [&]() {
        try {
            if (inputDocName_.empty()) { dialogError_ = "Document name is required."; return; }
            if (inputPages_.empty()) { dialogError_ = "Pages is required."; return; }
            if (inputPriority_.empty()) { dialogError_ = "Priority is required (1-5)."; return; }
            int pages = 0, prio = 0;
            try { pages = std::stoi(inputPages_); } catch(...) { dialogError_ = "Pages must be a number."; return; }
            try { prio = std::stoi(inputPriority_); } catch(...) { dialogError_ = "Priority must be a number 1-5."; return; }
            if (pages < 1) { dialogError_ = "Pages must be at least 1."; return; }
            if (prio < 1 || prio > 5) { dialogError_ = "Priority must be between 1 and 5."; return; }
            std::string id = spooler_.addJob(inputDocName_, pages, prio,
                                              auth_.getCurrentUsername());
            showAddDialog_ = false;
            statusMessage_ = "✓ Added " + id;
        } catch (...) {
            dialogError_ = "Something went wrong. Check your inputs.";
        }
    });
    auto addCancel = Button(" Cancel ", [&]() { showAddDialog_ = false; dialogError_.clear(); });

    // Cancel Job dialog
    auto cancelIdInput = Input(&inputJobId_, "Job ID (e.g. JOB-0001)");
    auto cancelJobBtn  = Button(" Cancel Job ", [&]() {
        showCancelDialog_ = true; dialogError_.clear(); inputJobId_.clear();
    });
    auto cancelConfirm = Button(" Confirm Cancel ", [&]() {
        std::string err;
        if (spooler_.cancelJob(inputJobId_, auth_.getCurrentUsername(), err)) {
            showCancelDialog_ = false;
            statusMessage_ = "✓ Canceled " + inputJobId_;
            spooler_.autoSave();
        } else {
            dialogError_ = err;
        }
    });
    auto cancelCancelBtn = Button(" Back ", [&]() { showCancelDialog_ = false; dialogError_.clear(); });

    // Delay Job dialog
    auto delayIdInput     = Input(&inputJobId_,      "Job ID");
    auto delayReasonInput = Input(&inputDelayReason_, "Delay reason (required)");
    auto delayJobBtn      = Button(" Delay Job ", [&]() {
        showDelayDialog_ = true; dialogError_.clear();
        inputJobId_.clear(); inputDelayReason_.clear();
    });
    auto delayConfirm = Button(" Set Delayed ", [&]() {
        std::string err;
        if (spooler_.delayJob(inputJobId_, inputDelayReason_,
                               auth_.getCurrentUsername(), err)) {
            showDelayDialog_ = false;
            statusMessage_ = "✓ Delayed " + inputJobId_;
            spooler_.autoSave();
        } else {
            dialogError_ = err;
        }
    });
    auto delayCancelBtn = Button(" Back ", [&]() { showDelayDialog_ = false; dialogError_.clear(); });

    // Restore Job dialog
    auto restoreIdInput = Input(&inputJobId_, "Job ID to restore");
    auto restoreJobBtn  = Button(" Restore Job ", [&]() {
        showRestoreDialog_ = true; dialogError_.clear(); inputJobId_.clear();
    });
    auto restoreConfirm = Button(" Restore ", [&]() {
        std::string err;
        if (spooler_.restoreJob(inputJobId_, auth_.getCurrentUsername(), err)) {
            showRestoreDialog_ = false;
            statusMessage_ = "✓ Restored " + inputJobId_;
            spooler_.autoSave();
        } else {
            dialogError_ = err;
        }
    });
    auto restoreCancelBtn = Button(" Back ", [&]() { showRestoreDialog_ = false; dialogError_.clear(); });

    // Priority dialog
    auto prioIdInput  = Input(&inputJobId_,      "Job ID");
    auto prioValInput = Input(&inputNewPriority_, "New priority 1–5");
    auto priorityJobBtn = Button(" Change Priority ", [&]() {
        if (!auth_.isAdmin()) { statusMessage_ = "⚠ ADMIN role required."; return; }
        showPriorityDialog_ = true; dialogError_.clear();
        inputJobId_.clear(); inputNewPriority_.clear();
    });
    auto prioConfirm = Button(" Apply ", [&]() {
        try {
            int p = std::stoi(inputNewPriority_);
            std::string err;
            if (spooler_.updatePriority(inputJobId_, p, auth_.getCurrentUsername(), err)) {
                showPriorityDialog_ = false;
                statusMessage_ = "✓ Priority updated for " + inputJobId_;
                spooler_.autoSave();
            } else {
                dialogError_ = err;
            }
        } catch (...) { dialogError_ = "Priority must be an integer 1–5."; }
    });
    auto prioCancelBtn = Button(" Back ", [&]() { showPriorityDialog_ = false; dialogError_.clear(); });

    // Container for all queue tab interactions
    auto queueTabComp = Container::Vertical({
        filterToggle,
        searchInput,
        Container::Horizontal({ addJobBtn, cancelJobBtn, delayJobBtn, restoreJobBtn, priorityJobBtn }),
        // Dialog sub-components
        Container::Vertical({ addDocInput, addPageInput, addPrioInput, addConfirm, addCancel }),
        Container::Vertical({ cancelIdInput, cancelConfirm, cancelCancelBtn }),
        Container::Vertical({ delayIdInput, delayReasonInput, delayConfirm, delayCancelBtn }),
        Container::Vertical({ restoreIdInput, restoreConfirm, restoreCancelBtn }),
        Container::Vertical({ prioIdInput, prioValInput, prioConfirm, prioCancelBtn }),
    });

    auto queueRenderer = Renderer(queueTabComp, [&]() -> Element {
        auto allJobs = spooler_.getAllJobs();

        // Apply filter
        std::vector<std::shared_ptr<PrintJob>> filtered;
        for (auto& j : allJobs) {
            // Status filter
            bool matchFilter = true;
            switch (filterStatus_) {
                case 1: matchFilter = (j->status == JobStatus::QUEUED);    break;
                case 2: matchFilter = (j->status == JobStatus::DELAYED);   break;
                case 3: matchFilter = (j->status == JobStatus::PRINTING);  break;
                case 4: matchFilter = (j->status == JobStatus::COMPLETED); break;
                case 5: matchFilter = (j->status == JobStatus::CANCELED);  break;
                default: break;
            }
            // ID search filter
            bool matchSearch = searchId_.empty() ||
                j->jobId.find(searchId_) != std::string::npos;

            if (matchFilter && matchSearch) filtered.push_back(j);
        }

        // Apply sort
        std::sort(filtered.begin(), filtered.end(),
            [&](const std::shared_ptr<PrintJob>& a, const std::shared_ptr<PrintJob>& b) {
                bool less = false;
                switch (sortColumn_) {
                    case 0: less = a->jobId        < b->jobId;        break;
                    case 1: less = a->documentName < b->documentName; break;
                    case 2: less = a->pages        < b->pages;        break;
                    case 3: less = a->priority     < b->priority;     break;
                    case 4: less = a->submittedAt  < b->submittedAt;  break;
                    default: break;
                }
                return sortAscending_ ? less : !less;
            });

        // Build table header
        auto colHdr = [&](const std::string& label, int col) -> Element {
            bool active = (sortColumn_ == col);
            std::string arrow = active ? (sortAscending_ ? " ▲" : " ▼") : "";
            return text(label + arrow) | bold
                   | color(active ? Palette::BRAND_BLUE : Color::White);
        };

        auto header = hbox({
            colHdr("Job ID",    0) | size(WIDTH, EQUAL, 10),
            text("│"), colHdr("Document",   1) | size(WIDTH, EQUAL, 22),
            text("│"), colHdr("Pgs",        2) | size(WIDTH, EQUAL,  5),
            text("│"), colHdr("P",          3) | size(WIDTH, EQUAL,  3),
            text("│"), colHdr("Status",     4) | size(WIDTH, EQUAL, 10),
            text("│"), text("Submitted") | bold | size(WIDTH, EQUAL, 10),
            text("│"), text("Printer")   | bold | size(WIDTH, EQUAL, 10),
            text("│"), text("Delay Reason") | bold | flex,
        }) | bgcolor(Palette::CARD_BG);

        Elements rows;
        rows.push_back(header);
        rows.push_back(separator() | color(Palette::BRAND_BLUE));

        for (const auto& j : filtered) {
            Color rowColor = jobStatusColor(j->status);
            std::string printerStr = j->assignedPrinter > 0
                ? "Printer-" + std::to_string(j->assignedPrinter)
                : "—";

            auto row = hbox({
                text(padRight(j->jobId, 10))
                    | color(Palette::BRAND_BLUE),
                text("│"), text(padRight(trunc(j->documentName, 22), 22))
                    | color(Color::White),
                text("│"), text(padRight(std::to_string(j->pages), 5))
                    | color(Palette::MUTED),
                text("│"), text("P" + std::to_string(j->priority))
                    | color(rowColor) | bold,
                text("│"), text(padRight(statusToString(j->status), 10))
                    | color(rowColor),
                text("│"), text(padRight(j->submittedAt, 10))
                    | color(Palette::MUTED),
                text("│"), text(padRight(printerStr, 10))
                    | color(Palette::INFO),
                text("│"), text(trunc(j->delayReason, 30))
                    | color(Palette::WARNING) | flex,
            });
            rows.push_back(row);
        }

        if (filtered.empty()) {
            rows.push_back(text("  (no jobs match the current filter)")
                           | color(Palette::MUTED));
        }

        auto tableElem = vbox(rows) | vscroll_indicator | frame
                         | size(HEIGHT, LESS_THAN, 22);

        // Action bar
        auto actionBar = hbox({
            addJobBtn->Render()      | color(Palette::SUCCESS),
            text(" "),
            cancelJobBtn->Render()   | color(Palette::ERROR_RED),
            text(" "),
            delayJobBtn->Render()    | color(Palette::WARNING),
            text(" "),
            restoreJobBtn->Render()  | color(Palette::INFO),
            text(" "),
            priorityJobBtn->Render() | color(Palette::BRAND_PURPLE),
        });

        auto mainElem = vbox({
            hbox({
                text("  ◉  JOB QUEUE") | bold | color(Palette::BRAND_BLUE),
                filler(),
                text("Sort: col ") | color(Palette::MUTED),
                text(std::to_string(sortColumn_)) | color(Palette::INFO),
                text("  Total: " + std::to_string(filtered.size()) + " / "
                     + std::to_string(allJobs.size())) | color(Palette::MUTED),
            }),
            separator(),
            hbox({
                text("Filter: ") | color(Palette::MUTED),
                filterToggle->Render(),
                text("  Search: ") | color(Palette::MUTED),
                searchInput->Render() | size(WIDTH, EQUAL, 20) | borderLight,
            }),
            separator(),
            tableElem,
            separator(),
            actionBar,
        });

        // ── Modals ────────────────────────────────────────────────────────────
        auto makeModal = [&](const std::string& title, Element body) -> Element {
            return vbox({
                text(title) | bold | color(Palette::BRAND_BLUE),
                separator(),
                body,
                separator(),
                dialogError_.empty() ? text("") :
                    text("⚠  " + dialogError_) | color(Palette::ERROR_RED),
            }) | border | size(WIDTH, EQUAL, 48);
        };

        if (showAddDialog_) {
            auto d = makeModal("  Add New Print Job", vbox({
                text("Document Name:") | color(Palette::MUTED),
                addDocInput->Render()  | borderLight,
                text("Pages:") | color(Palette::MUTED),
                addPageInput->Render() | borderLight,
                text("Priority (1=highest, 5=lowest):") | color(Palette::MUTED),
                addPrioInput->Render() | borderLight,
                hbox({ addConfirm->Render() | color(Palette::SUCCESS),
                        text("  "), addCancel->Render() }),
            }));
            return dbox({ mainElem | dim, d | center }) | flex;
        }
        if (showCancelDialog_) {
            // Build hint: show cancellable jobs
            Elements cancelHints;
            cancelHints.push_back(text("Cancellable jobs (Queued/Delayed):") | color(Palette::MUTED));
            int shown = 0;
            for (const auto& j : allJobs) {
                if (j->status == JobStatus::QUEUED || j->status == JobStatus::DELAYED) {
                    cancelHints.push_back(
                        hbox({ text("  " + j->jobId) | color(Palette::BRAND_BLUE) | bold,
                               text("  " + trunc(j->documentName,18)) | color(Color::White),
                               text("  P" + std::to_string(j->priority)) | color(Palette::WARNING) })
                    );
                    if (++shown >= 6) break;
                }
            }
            if (shown == 0) cancelHints.push_back(text("  (none available)") | color(Palette::MUTED));
            auto d = makeModal("  Cancel a Job", vbox({
                vbox(cancelHints),
                separator(),
                text("Enter Job ID to cancel:") | color(Palette::MUTED),
                cancelIdInput->Render() | borderLight,
                hbox({ cancelConfirm->Render() | color(Palette::ERROR_RED),
                       text("  "), cancelCancelBtn->Render() }),
            }));
            return dbox({ mainElem | dim, d | center }) | flex;
        }
        if (showDelayDialog_) {
            Elements delayHints;
            delayHints.push_back(text("Queued jobs (can be delayed):") | color(Palette::MUTED));
            int shown2 = 0;
            for (const auto& j : allJobs) {
                if (j->status == JobStatus::QUEUED) {
                    delayHints.push_back(
                        hbox({ text("  " + j->jobId) | color(Palette::BRAND_BLUE) | bold,
                               text("  " + trunc(j->documentName,18)) | color(Color::White),
                               text("  P" + std::to_string(j->priority)) | color(Palette::WARNING) })
                    );
                    if (++shown2 >= 6) break;
                }
            }
            if (shown2 == 0) delayHints.push_back(text("  (no queued jobs)") | color(Palette::MUTED));
            auto d = makeModal("  Delay a Job", vbox({
                vbox(delayHints),
                separator(),
                text("Job ID:") | color(Palette::MUTED),
                delayIdInput->Render() | borderLight,
                text("Delay reason (required):") | color(Palette::MUTED),
                delayReasonInput->Render() | borderLight,
                hbox({ delayConfirm->Render() | color(Palette::WARNING),
                       text("  "), delayCancelBtn->Render() }),
            }));
            return dbox({ mainElem | dim, d | center }) | flex;
        }
        if (showRestoreDialog_) {
            Elements restoreHints;
            restoreHints.push_back(text("Delayed jobs (can be restored):") | color(Palette::MUTED));
            int shown3 = 0;
            for (const auto& j : allJobs) {
                if (j->status == JobStatus::DELAYED) {
                    restoreHints.push_back(
                        hbox({ text("  " + j->jobId) | color(Palette::BRAND_BLUE) | bold,
                               text("  " + trunc(j->documentName,18)) | color(Color::White),
                               text("  " + trunc(j->delayReason,15)) | color(Palette::WARNING) })
                    );
                    if (++shown3 >= 6) break;
                }
            }
            if (shown3 == 0) restoreHints.push_back(text("  (no delayed jobs)") | color(Palette::MUTED));
            auto d = makeModal("  Restore a Delayed Job", vbox({
                vbox(restoreHints),
                separator(),
                text("Job ID to restore:") | color(Palette::MUTED),
                restoreIdInput->Render() | borderLight,
                hbox({ restoreConfirm->Render() | color(Palette::SUCCESS),
                       text("  "), restoreCancelBtn->Render() }),
            }));
            return dbox({ mainElem | dim, d | center }) | flex;
        }
        if (showPriorityDialog_) {
            Elements prioHints;
            prioHints.push_back(text("Queued jobs (can change priority):") | color(Palette::MUTED));
            int shown4 = 0;
            for (const auto& j : allJobs) {
                if (j->status == JobStatus::QUEUED) {
                    prioHints.push_back(
                        hbox({ text("  " + j->jobId) | color(Palette::BRAND_BLUE) | bold,
                               text("  " + trunc(j->documentName,18)) | color(Color::White),
                               text("  P" + std::to_string(j->priority)) | color(Palette::WARNING) })
                    );
                    if (++shown4 >= 6) break;
                }
            }
            if (shown4 == 0) prioHints.push_back(text("  (no queued jobs)") | color(Palette::MUTED));
            auto d = makeModal("  Change Job Priority", vbox({
                vbox(prioHints),
                separator(),
                text("Job ID:") | color(Palette::MUTED),
                prioIdInput->Render() | borderLight,
                text("New Priority (1–5):") | color(Palette::MUTED),
                prioValInput->Render() | borderLight,
                hbox({ prioConfirm->Render() | color(Palette::BRAND_PURPLE),
                       text("  "), prioCancelBtn->Render() }),
            }));
            return dbox({ mainElem | dim, d | center }) | flex;
        }

        return mainElem | flex;
    });

    // ─── Printers Tab ─────────────────────────────────────────────────────
    std::string printerIdInput;
    auto printerIdInp = Input(&printerIdInput, "1–5");
    auto offlineBtn   = Button(" Set Offline ", [&]() {
        if (!auth_.isAdmin()) { statusMessage_ = "⚠ ADMIN role required."; return; }
        try {
            int pid = std::stoi(printerIdInput);
            std::string err;
            spooler_.setPrinterOffline(pid, auth_.getCurrentUsername(), err);
            statusMessage_ = err.empty() ? "✓ Printer-" + printerIdInput + " → OFFLINE" : "⚠ " + err;
        } catch (...) { statusMessage_ = "⚠ Invalid printer ID."; }
    });
    auto onlineBtn = Button(" Set Online ", [&]() {
        if (!auth_.isAdmin()) { statusMessage_ = "⚠ ADMIN role required."; return; }
        try {
            int pid = std::stoi(printerIdInput);
            std::string err;
            spooler_.setPrinterOnline(pid, auth_.getCurrentUsername(), err);
            statusMessage_ = err.empty() ? "✓ Printer-" + printerIdInput + " → ONLINE" : "⚠ " + err;
        } catch (...) { statusMessage_ = "⚠ Invalid printer ID."; }
    });
    auto demoToggle = Button(" Toggle Demo Mode ", [&]() {
            demoMode_ = !demoMode_;
            spooler_.setSpeedMultiplier(demoMode_ ? 10.0 : 1.0);
            statusMessage_ = demoMode_ ? "✓ Demo mode: 10× speed" : "✓ Normal speed (1×)";
        });

    // Pause All / Resume All button for easy demo
    auto pauseAllBtn = Button(" Pause All Printers ", [&]() {
        if (!auth_.isAdmin()) { statusMessage_ = "⚠ ADMIN role required."; return; }
        for (int i = 1; i <= SpoolerService::NUM_PRINTERS; ++i) {
            std::string err;
            spooler_.setPrinterOffline(i, auth_.getCurrentUsername(), err);
        }
        statusMessage_ = "✓ All printers set OFFLINE — heap will now stay visible";
    });
    auto resumeAllBtn = Button(" Resume All Printers ", [&]() {
        if (!auth_.isAdmin()) { statusMessage_ = "⚠ ADMIN role required."; return; }
        for (int i = 1; i <= SpoolerService::NUM_PRINTERS; ++i) {
            std::string err;
            spooler_.setPrinterOnline(i, auth_.getCurrentUsername(), err);
        }
        statusMessage_ = "✓ All printers back ONLINE";
    });

    auto printerTabComp = Container::Vertical({
        printerIdInp,
        Container::Horizontal({ offlineBtn, onlineBtn }),
        Container::Horizontal({ pauseAllBtn, resumeAllBtn }),
        demoToggle,
    });
    printerTabComp->SetActiveChild(printerIdInp);

    auto printerRenderer = Renderer(printerTabComp, [&]() -> Element {
        auto printers = spooler_.getPrinters();

        Elements printerCards;
        for (const auto* p : printers) {
            Color statColor = printerStatusColor(p->status);
            auto badge = text("  " + printerStatusToString(p->status) + "  ")
                         | bgcolor(statColor) | color(Color::Black) | bold;

            std::string jobLine = "Idle";
            if (p->status == PrinterStatus::PRINTING) {
                jobLine = p->currentJobId + "  ─  " + trunc(p->currentJobName, 24);
            }

            auto card = vbox({
                hbox({
                    text(p->name) | bold | color(Palette::BRAND_BLUE),
                    text("  "),
                    badge,
                    filler(),
                    text(std::to_string(p->jobsCompleted) + " jobs done")
                        | color(Palette::MUTED),
                }),
                text(jobLine) | color(Color::White),
                progressBar(p->getProgressPercent()),
                hbox({
                    text("Speed: ") | color(Palette::MUTED),
                    text(std::to_string(static_cast<int>(p->pagesPerSecond
                         * spooler_.getSpeedMultiplier())) + " pg/s")
                        | color(Palette::INFO),
                    text("  Pages: ") | color(Palette::MUTED),
                    text(std::to_string(p->pagesCompleted.load())
                         + "/" + std::to_string(p->totalPages.load()))
                        | color(Palette::WARNING),
                }),
            }) | borderRounded | color(statColor);

            printerCards.push_back(card);
        }

        auto controls = vbox({
            text("  ⚙  ADMIN CONTROLS") | bold | color(Palette::BRAND_PURPLE),
            separator(),
            hbox({
                text("Printer ID: ") | color(Palette::MUTED),
                printerIdInp->Render() | borderLight | size(WIDTH, EQUAL, 5),
                text("  "),
                offlineBtn->Render() | color(Palette::ERROR_RED),
                text("  "),
                onlineBtn->Render()  | color(Palette::SUCCESS),
            }),
            text(""),
            hbox({
                pauseAllBtn->Render() | color(Palette::ERROR_RED),
                text("  "),
                resumeAllBtn->Render() | color(Palette::SUCCESS),
            }),
            text(""),
            hbox({
                demoToggle->Render() | color(Palette::WARNING),
                text(demoMode_ ? "  [10× DEMO ON]" : "  [1× Normal]")
                    | color(demoMode_ ? Palette::WARNING : Palette::MUTED),
            }),
            separator(),
            text(auth_.isAdmin() ? "  Logged in as ADMIN — full control"
                                 : "  ⚠  USER role — printer control locked")
                | color(auth_.isAdmin() ? Palette::SUCCESS : Palette::ERROR_RED),
        }) | borderRounded | color(Palette::BRAND_PURPLE);

        return vbox({
            text("  ◉  PRINTER STATUS PANEL") | bold | color(Palette::BRAND_BLUE),
            separator(),
            vbox(printerCards),
            separator(),
            controls,
        });
    });

    // ─── Heap View Tab ─────────────────────────────────────────────────────
    auto heapRenderer = Renderer([&]() -> Element {
        auto heapArr = spooler_.getHeapSnapshot();

        // Build the linear array display
        std::string arrayStr = "[ ";
        for (size_t i = 0; i < heapArr.size(); ++i) {
            const auto& j = heapArr[i];
            arrayStr += j->jobId + "(P" + std::to_string(j->priority) + ")";
            if (i + 1 < heapArr.size()) arrayStr += " | ";
        }
        arrayStr += " ]";

        // Build ASCII tree diagram (levels 0–3 for readability)
        Elements treeLines;

        // Level 0: root (index 0)
        // Level 1: indices 1-2
        // Level 2: indices 3-6
        // Level 3: indices 7-14
        struct Level { int start; int end; };
        std::vector<Level> levels = {{0,1},{1,3},{3,7},{7,15},{15,31}};
        std::string indent = "";

        for (size_t lvl = 0; lvl < levels.size(); ++lvl) {
            const auto& L = levels[lvl];
            if (L.start >= static_cast<int>(heapArr.size())) break;

            int padding = static_cast<int>(levels.size() - lvl) * 3;
            std::string spacer(static_cast<size_t>(padding), ' ');
            std::string line = spacer;

            for (int i = L.start; i < L.end && i < static_cast<int>(heapArr.size()); ++i) {
                const auto& j = heapArr[static_cast<size_t>(i)];
                line += "[" + j->jobId + " P" + std::to_string(j->priority) + "]  ";
            }

            Color levelColor = (lvl == 0) ? Palette::SUCCESS :
                               (lvl == 1) ? Palette::BRAND_BLUE :
                               (lvl == 2) ? Palette::INFO : Palette::MUTED;

            treeLines.push_back(
                hbox({
                    text("L" + std::to_string(lvl) + ": ") | color(Palette::MUTED),
                    text(line) | color(levelColor),
                })
            );
        }

        Element heapEmptyHint = text("");
        if (heapArr.empty()) {
            heapEmptyHint = vbox({
                text("  ⚠  Heap is empty. To see it populated:") | color(Palette::WARNING) | bold,
                text("  1. Go to Printers tab → set all 5 printers OFFLINE") | color(Palette::MUTED),
                text("  2. Go to Job Queue tab → Add several jobs") | color(Palette::MUTED),
                text("  3. Come back here — jobs will be visible in the tree!") | color(Palette::MUTED),
                text("  (Or just add jobs at normal speed — they stay queued for ~30 seconds each)") | color(Palette::MUTED),
            }) | borderRounded | color(Palette::WARNING);
        }

        return vbox({
            text("  ◉  HEAP VISUALIZATION") | bold | color(Palette::BRAND_BLUE),
            separator(),
            hbox({
                text("Heap Size: ") | color(Palette::MUTED),
                text(std::to_string(heapArr.size()) + " jobs") | color(Palette::SUCCESS) | bold,
                filler(),
                text("Root: ") | color(Palette::MUTED),
                heapArr.empty()
                    ? text("(empty — add jobs with printers offline)") | color(Palette::MUTED)
                    : text(heapArr[0]->jobId + " [P"
                           + std::to_string(heapArr[0]->priority) + "]")
                      | color(Palette::SUCCESS) | bold,
            }),
            separator(),
            text("■  Internal Array (heap order):") | bold | color(Palette::BRAND_PURPLE),
            paragraph(arrayStr) | color(Palette::INFO),
            separator(),
            text("■  Tree Diagram (level-by-level):") | bold | color(Palette::BRAND_PURPLE),
            heapArr.empty() ? heapEmptyHint : vbox(treeLines),
            separator(),
            vbox({
                text("  Heap Properties:") | bold,
                text("  • Priority 1 = highest = root (min-heap)") | color(Palette::MUTED),
                text("  • Parent(i) = (i-1)/2, Left(i) = 2i+1, Right(i) = 2i+2") | color(Palette::MUTED),
                text("  • siftUp: O(log n)  |  siftDown: O(log n)  |  heapify: O(n)") | color(Palette::MUTED),
                text("  • No STL heap operations used anywhere in this implementation") | color(Palette::SUCCESS),
            }) | borderRounded | color(Palette::MUTED),
        });
    });

    // ─── Audit Log Tab ─────────────────────────────────────────────────────
    auto exportBtn = Button(" Export Log to File ", [&]() {
        if (!auth_.isAdmin()) { statusMessage_ = "⚠ ADMIN role required."; return; }
        std::string path = dataDir_ + "/audit_log.txt";
        bool ok = audit_.exportToFile(path);
        statusMessage_ = ok ? "✓ Log exported to " + path : "⚠ Export failed.";
    });

    auto auditTabComp = Container::Vertical({ exportBtn });

    auto auditRenderer = Renderer(auditTabComp, [&]() -> Element {
        auto logs = audit_.getLogs();

        Elements logRows;
        // Show newest last (already in chronological order)
        for (const auto& entry : logs) {
            Color c;
            switch (entry.type) {
                case AuditEventType::JOB_ADDED:
                case AuditEventType::JOB_RESTORED:    c = Palette::SUCCESS;       break;
                case AuditEventType::JOB_CANCELED:    c = Palette::ERROR_RED;     break;
                case AuditEventType::JOB_DELAYED:      c = Palette::WARNING;       break;
                case AuditEventType::JOB_COMPLETED:   c = Color::GrayLight;       break;
                case AuditEventType::USER_LOGIN:
                case AuditEventType::USER_LOGOUT:
                case AuditEventType::SESSION_STARTED:
                case AuditEventType::SESSION_ENDED:    c = Palette::BRAND_PURPLE;  break;
                case AuditEventType::PRINTER_STATUS_CHANGED: c = Palette::BRAND_BLUE; break;
                default:                               c = Palette::INFO;           break;
            }
            logRows.push_back(text(entry.format()) | color(c));
        }
        if (logRows.empty()) {
            logRows.push_back(text("  (no audit events yet)") | color(Palette::MUTED));
        }

        auto logView = vbox(logRows) | vscroll_indicator | frame
                       | size(HEIGHT, LESS_THAN, 28);

        return vbox({
            text("  ◉  AUDIT LOG") | bold | color(Palette::BRAND_BLUE),
            separator(),
            hbox({
                text("Entries: ") | color(Palette::MUTED),
                text(std::to_string(logs.size())) | color(Palette::INFO) | bold,
                filler(),
                exportBtn->Render() | color(Palette::BRAND_PURPLE),
            }),
            separator(),
            logView,
        });
    });

    // ═══════════════════════════════════════════════════════════════════════
    // MAIN WINDOW ASSEMBLY
    // ═══════════════════════════════════════════════════════════════════════

    auto logoutBtn = Button(" Logout ", [&]() {
        spooler_.shutdown(auth_.getCurrentUsername());
        audit_.log(AuditEventType::USER_LOGOUT, "", "Session ended",
                   auth_.getCurrentUsername());
        auth_.logout();
        // Reset ALL UI state for clean next login
        currentScreen_ = 0;
        selectedTab_   = 0;
        filterStatus_  = 0;
        searchId_.clear();
        statusMessage_.clear();
        dialogError_.clear();
        inputDocName_.clear(); inputPages_.clear(); inputPriority_.clear();
        inputJobId_.clear(); inputDelayReason_.clear(); inputNewPriority_.clear();
        showAddDialog_ = showCancelDialog_ = showDelayDialog_ =
        showRestoreDialog_ = showPriorityDialog_ = showSignupDialog_ = false;
        demoMode_ = false;
    });

    auto mainTabContainer = Container::Tab({
        dashboardRenderer,
        queueRenderer,
        printerRenderer,
        heapRenderer,
        auditRenderer,
    }, &selectedTab_);

    auto mainWindowComp = Container::Vertical({
        tabToggle,
        mainTabContainer,
        logoutBtn,
    });

    auto mainWindowRenderer = Renderer(mainWindowComp, [&]() -> Element {
        auto stats = spooler_.getDashboardStats();

        // ── Header ─────────────────────────────────────────────────────────
        auto header = hbox({
            text(" ◈ ") | color(Palette::BRAND_BLUE) | bold,
            text("ADVANCED PRINT SPOOLER") | color(Color::White) | bold,
            text(" SIMULATOR ") | color(Palette::BRAND_PURPLE) | bold,
            text("v1.0") | color(Palette::MUTED),
            filler(),
            text("👤 ") | color(Palette::MUTED),
            text(auth_.getCurrentUsername()) | color(Palette::SUCCESS) | bold,
            text(std::string(" [") + (auth_.isAdmin() ? "ADMIN" : "USER") + "]")
                | color(auth_.isAdmin() ? Palette::WARNING : Palette::INFO),
            text("  ⏰ ") | color(Palette::MUTED),
            text(currentTimestamp()) | color(Palette::INFO),
            text("  "),
            logoutBtn->Render(),
        }) | bgcolor(Palette::HEADER_BG);

        // ── Tab bar ────────────────────────────────────────────────────────
        auto tabs = hbox({
            tabToggle->Render() | color(Palette::BRAND_BLUE),
        }) | bgcolor(Palette::CARD_BG);

        // ── Status bar ──────────────────────────────────────────────────────
        Color statusColor = Palette::MUTED;
        if (!statusMessage_.empty()) {
            if (statusMessage_.rfind("✓", 0) == 0) statusColor = Palette::SUCCESS;
            else if (statusMessage_.rfind("⚠", 0) == 0) statusColor = Palette::WARNING;
        }
        auto statusBar = hbox({
            text(" Q:" + std::to_string(stats.totalQueued)   ) | color(Palette::INFO),
            text(" D:" + std::to_string(stats.totalDelayed)  ) | color(Palette::WARNING),
            text(" P:" + std::to_string(stats.totalPrinting) ) | color(Palette::SUCCESS),
            text(" C:" + std::to_string(stats.totalCompleted)) | color(Color::GrayLight),
            text(" X:" + std::to_string(stats.totalCanceled) ) | color(Palette::ERROR_RED),
            text("  │  ") | color(Palette::MUTED),
            text("Printers: " + std::to_string(stats.activePrinters)
                 + "/" + std::to_string(SpoolerService::NUM_PRINTERS)) | color(Palette::INFO),
            text("  │  Saved: ") | color(Palette::MUTED),
            text(stats.lastSaved) | color(Palette::WARNING),
            filler(),
            text(statusMessage_) | color(statusColor),
            text("  "),
        }) | bgcolor(Palette::CARD_BG);

        return vbox({
            header,
            tabs,
            separator() | color(Palette::BRAND_BLUE),
            mainTabContainer->Render() | flex,
            separator() | color(Palette::MUTED),
            statusBar,
        });
    });

    // ═══════════════════════════════════════════════════════════════════════
    // ROOT COMPONENT: Login ↔ Main window switcher
    // ═══════════════════════════════════════════════════════════════════════

    auto rootComp = Container::Tab({
        loginScreenRenderer,
        mainWindowRenderer,
    }, &currentScreen_);

    auto rootRenderer = Renderer(rootComp, [&]() -> Element {
        return rootComp->Render();
    });

    // Handle global keyboard shortcuts
    auto rootWithKeys = CatchEvent(rootRenderer, [&](Event e) -> bool {
        if (e == Event::Escape) {
            // Close any open dialog
            showAddDialog_ = showCancelDialog_ = showDelayDialog_ =
            showRestoreDialog_ = showPriorityDialog_ = false;
            dialogError_.clear();
            return true;
        }
        // Ctrl+1..5: switch tabs in main window (only when no dialog is open)
        bool anyDialogOpen = showAddDialog_ || showCancelDialog_ || showDelayDialog_ ||
                             showRestoreDialog_ || showPriorityDialog_;
        if (currentScreen_ == 1 && !anyDialogOpen && selectedTab_ != 2) {
            if (e == Event::Character('1')) { selectedTab_ = 0; return true; }
            if (e == Event::Character('2')) { selectedTab_ = 1; return true; }
            if (e == Event::Character('3')) { selectedTab_ = 2; return true; }
            if (e == Event::Character('4')) { selectedTab_ = 3; return true; }
            if (e == Event::Character('5')) { selectedTab_ = 4; return true; }
            // S = cycle sort column (Job Queue tab), A = toggle sort direction
            if (selectedTab_ == 1) {
                if (e == Event::Character('s') || e == Event::Character('S')) {
                    sortColumn_ = (sortColumn_ + 1) % 5;
                    return true;
                }
                if (e == Event::Character('a') || e == Event::Character('A')) {
                    sortAscending_ = !sortAscending_;
                    return true;
                }
            }
        }
        return false;
    });

    // ── 500ms Refresh Thread ──────────────────────────────────────────────────
    std::atomic<bool> uiRunning(true);
    std::thread refreshThread([&screen, &uiRunning]() {
        while (uiRunning.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            screen.PostEvent(Event::Custom); // Trigger re-render
        }
    });

    // Enter the FTXUI event loop (blocks until screen.ExitLoopClosure() is called)
    screen.Loop(rootWithKeys);

    // Clean up refresh thread
    uiRunning.store(false);
    if (refreshThread.joinable()) refreshThread.join();
}
