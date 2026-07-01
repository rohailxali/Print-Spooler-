# Advanced Print Spooler Simulator v1.0

> A production-quality C++ terminal application demonstrating advanced data structures,
> concurrent programming, and layered software architecture.
> Built as a Data Structures semester project.

---

## Project Description

The Advanced Print Spooler Simulator is a fully featured mini operating-system printer
manager implemented in C++17. It simulates 5 concurrent virtual printers competing for
print jobs dispatched by a custom Min-Heap priority queue. Every job is indexed for O(1)
lookup via a custom Hash Map with separate chaining. The system features a polished
multi-panel terminal UI (FTXUI), role-based authentication, complete audit logging,
and persistent state across sessions.

---

## Prerequisites

| Tool | Minimum Version | Notes |
|------|-----------------|-------|
| CMake | 3.16 | Required for FetchContent |
| C++ Compiler | GCC 9 / Clang 10 / MSVC 2019 | C++17 support required |
| Internet access | — | To download FTXUI during cmake configure |
| Git | Any | Used by FetchContent internally |

**Windows**: Requires Windows 10 1511+ for ANSI escape code support (VT processing).

---

## Build Instructions

```bash
# Clone / enter the project directory
cd "c:/Projects/Print Spooler"

# Create build directory and configure (downloads FTXUI automatically)
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release

# Build (all platforms)
cmake --build build --config Release

# Run
./build/Release/PrintSpooler       # Windows (MSVC)
./build/PrintSpooler               # Linux / macOS / MinGW
```

### Quick one-liner (Linux / macOS / MinGW)
```bash
cmake -B build -S . && cmake --build build && ./build/PrintSpooler
```

---

## Running the Application

On **first run**, a default admin account is auto-created and displayed in the terminal:
```
Username: admin
Password: admin123
```
**Change this password immediately after first login** (via Sign Up to create your own account).

### Keyboard Shortcuts
| Key | Action |
|-----|--------|
| `1`–`5` | Switch tabs (Dashboard / Queue / Printers / Heap / Log) |
| `Tab` | Move focus between UI elements |
| `Enter` | Activate button / confirm |
| `Esc` | Close any open dialog |
| `Ctrl+C` | Graceful shutdown (saves state) |

---

## 5-Minute Instructor Demo Script

**Step 1 – Login**
Log in with `admin` / `admin123`. Note the admin badge in the header.

**Step 2 – Add Jobs (AC-01)**
Navigate to "Job Queue" → click "Add Job". Add these jobs:
- "Thesis_Final.pdf", 50 pages, Priority 1
- "Invoice_March.doc", 5 pages, Priority 3
- "Brochure.pdf", 20 pages, Priority 2
- "Budget_Report.xls", 8 pages, Priority 1
- Add 6 more with mixed priorities (total ~10 jobs)

Observe the Heap View tab — the P1 jobs appear at the root.

**Step 3 – Watch Printers (AC-08)**
Switch to "Dashboard". Watch 5 printers pick up jobs in real-time (P1 first).
Enable "Demo Mode (10×)" in the Printers tab for faster demonstration.

**Step 4 – Delay Jobs (AC-02)**
Delay 3 jobs with reasons (e.g., "Awaiting approval"). Confirm printers skip them.
Restore 1 — confirm a printer picks it up within seconds.

**Step 5 – Cancel Jobs (AC-03)**
Cancel 3 jobs by ID. Confirm they disappear from the queue table.
Observe the hashmap would return null for those IDs (shown in Audit Log).

**Step 6 – Priority Change (AC-04)**
Take a P4 job. Change it to P1. Switch to Heap View — it should now be at the root.
Within seconds, a printer should pick it up next.

**Step 7 – Role Enforcement (AC-06)**
Log out. Create a USER account. Log in as USER.
Try to take a printer offline → see "ADMIN role required" message.

**Step 8 – Persistence (AC-05)**
Exit the app (Ctrl+C or Logout). Relaunch. All pending jobs are restored.
Note: job IDs continue from where they left off (no duplicates).

**Step 9 – Audit Log (AC-07)**
Open the Audit Log tab. Every action is timestamped and categorized.
Export to file with the "Export Log" button.

---

## Data Structure Design

### MinHeap (ds/MinHeap.h)
- **Type**: Array-based min-heap, zero-indexed
- **Internal storage**: `std::vector<T>` used as a plain dynamic array
  (no STL heap operations: `make_heap`, `push_heap`, `pop_heap` are absent)
- **Ordering**: Priority 1 = root (highest priority job printed first)
- **Operations**: insert O(log n), extractMin O(log n), removeAt O(log n),
  updateKey O(log n), heapify O(n) — Floyd's algorithm
- **Comparator**: Separate `JobCompare` struct, priority tie-broken by submission time

### HashMap (ds/HashMap.h)
- **Strategy**: Separate chaining (each bucket = head of singly-linked list)
- **Hash function**: FNV-1a 32-bit (fast, excellent distribution for string keys)
- **Load factor**: 0.75 threshold → doubles capacity on rehash
- **Operations**: insert/get/remove all O(1) average case

### Why These Structures?
- **MinHeap**: Perfect for a priority queue where we need the highest-priority job
  in O(1) (peek) and O(log n) extraction. Supports priority updates for re-scheduling.
- **HashMap**: O(1) average lookup by Job ID is essential — printers and UI both
  need to find specific jobs quickly. Separate chaining is simpler to implement
  correctly than open addressing (no tombstone markers needed for deletion).

### Thread Safety Strategy
- A single `std::mutex spoolerMutex_` guards all shared data structures.
- Printer threads hold the lock only briefly (job dequeue + completion marking).
- Heavy work (sleep simulation) runs outside the lock.
- `std::condition_variable jobAvailable_` prevents busy-waiting.
- `std::atomic<int> pagesCompleted` in each Printer allows the UI to read
  progress without acquiring the mutex (relaxed memory order is sufficient).
- `std::atomic<bool> running_` ensures all threads see the shutdown signal immediately.

---

## Known Limitations

1. **Heap visualization** renders a maximum of 5 levels (index 0–30). Very large
   queues (>30 jobs) show the array representation but truncate the tree diagram.
2. **Password security**: FNV-1a with a static salt is appropriate for a university
   demo but not for production use. Use bcrypt or Argon2 for real systems.
3. **Concurrent printer threads + TUI**: On very slow systems, the 500ms refresh
   may feel sluggish. Reduce to 250ms in TUIRenderer.cpp line ~24 if needed.
4. **Windows MSVC**: Build with `/utf-8` (already set in CMakeLists.txt) to ensure
   Unicode box-drawing characters render correctly.
5. **Cancel while printing**: The current design does not forcefully interrupt a
   running print job (this mirrors real printer behavior). The job will finish
   naturally. Only QUEUED and DELAYED jobs can be canceled.
