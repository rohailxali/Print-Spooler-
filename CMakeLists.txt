cmake_minimum_required(VERSION 3.16)
project(PrintSpooler VERSION 1.0.0 LANGUAGES CXX)

# ── C++17 Standard ──────────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ── Compiler Warnings (strict, treat as errors on MSVC) ─────────────────────────
if(MSVC)
    add_compile_options(/W4 /utf-8)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Wno-unused-parameter)
endif()

# ── Fetch FTXUI (cross-platform terminal UI library) ───────────────────────────
include(FetchContent)
FetchContent_Declare(
    ftxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI
    GIT_TAG        v5.0.0
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE
)
set(FTXUI_QUIET_MODE ON)
FetchContent_MakeAvailable(ftxui)

# ── Source Files ────────────────────────────────────────────────────────────────
set(SOURCES
    main.cpp
    model/PrintJob.cpp
    model/Printer.cpp
    service/SpoolerService.cpp
    service/AuthService.cpp
    service/AuditService.cpp
    storage/FileManager.cpp
    ui/TUIRenderer.cpp
)

# ── Executable ──────────────────────────────────────────────────────────────────
add_executable(PrintSpooler ${SOURCES})

# ── Include Directories ─────────────────────────────────────────────────────────
target_include_directories(PrintSpooler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# ── Threading ───────────────────────────────────────────────────────────────────
find_package(Threads REQUIRED)
target_link_libraries(PrintSpooler PRIVATE Threads::Threads)

# ── Link FTXUI ──────────────────────────────────────────────────────────────────
target_link_libraries(PrintSpooler PRIVATE
    ftxui::screen
    ftxui::dom
    ftxui::component
)

# ── Windows-specific Settings ───────────────────────────────────────────────────
if(WIN32)
    # Ensure Unicode support and modern console API
    target_compile_definitions(PrintSpooler PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
    # Link to additional Windows libs if needed
    target_link_libraries(PrintSpooler PRIVATE kernel32)
endif()

# ── Ensure data/ directory exists next to the executable ───────────────────────
add_custom_command(TARGET PrintSpooler POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:PrintSpooler>/data
    COMMENT "Creating data directory"
)
