# Presentation logic: list models and controllers. No QML files and no QML type
# registration, so every class here is constructible from a plain test binary.
add_library(mole_ui STATIC
    AppController.h
    AppController.cpp
    Palette.h
    Palette.cpp
    IconSet.h
    IconSet.cpp
    DragSource.h
    DragSource.cpp
    PastePlan.h
    PastePlan.cpp
    FileLauncher.h
    FileLauncher.cpp
    SessionStore.h
    SessionStore.cpp
    UpdateCheck.h
    UpdateCheck.cpp
    ModelCatalog.h
    ModelCatalog.cpp
    ModelDownloadTask.h
    ModelDownloadTask.cpp

    models/CommandPaletteModel.h
    models/CommandPaletteModel.cpp
    models/BookmarkModel.h
    models/BookmarkModel.cpp
    models/FileListModel.h
    models/FileListModel.cpp
    models/TableModel.h
    models/TableModel.cpp
    models/BreakdownModel.h
    models/BreakdownModel.cpp
    models/DuplicateGroupModel.h
    models/DuplicateGroupModel.cpp
    models/BrowserPaneController.h
    models/BrowserPaneController.cpp
    ThumbnailCache.h
    ThumbnailCache.cpp
    ThumbnailSource.h
    ThumbnailSource.cpp

    TimeWords.h
    TimeWords.cpp
    models/RepositoryInfo.h
    models/RepositoryInfo.cpp
    models/DriveListModel.h
    models/DriveListModel.cpp
    models/TerminalController.h
    models/TerminalController.cpp
    models/TaskListModel.h
    models/TaskListModel.cpp
    models/TabsModel.h
    models/TabsModel.cpp
)

add_library(mole::ui ALIAS mole_ui)

target_include_directories(mole_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
# QtGui only for QDesktopServices; there is still no widget or window here, so
# the tests keep running headless.
#
# Network is the update check and nothing else -- one conditional GET of the
# release manifest, on the event loop, at startup. PRIVATE because no header here
# mentions it: UpdateCheck.h forward-declares what it holds, so nothing that links
# this library has to know Qt Network exists, while the library itself still
# carries the link. It stays out of mole_core deliberately, so the console runner
# and every headless tool do not acquire an HTTP stack for a window's benefit.
target_link_libraries(mole_ui
    PUBLIC mole_host Qt6::Gui
    # Concurrent for the one thing here that must not run on the thread that
    # draws and is not a Task: deriving the credential key. See ADR-0090.
    PRIVATE mole_flags Qt6::Network Qt6::Concurrent)

# The bundled icons: Lucide, ISC, exactly as the set publishes them -- only the
# ones an action uses. Listed, so a file added here is a decision rather than
# whatever a glob picked up. Read by IconSet. See ADR-0118.
qt_add_resources(mole_ui "mole_icons"
    PREFIX "/mole"
    FILES
    icons/arrow-left-right.svg
    icons/bell.svg
    icons/bookmark-minus.svg
    icons/bookmark-plus.svg
    icons/bookmark.svg
    icons/calendar-clock.svg
    icons/chart-pie.svg
    icons/check-check.svg
    icons/clipboard-copy.svg
    icons/clipboard-list.svg
    icons/clipboard-paste.svg
    icons/cloud.svg
    icons/columns-2.svg
    icons/copy.svg
    icons/database.svg
    icons/download.svg
    icons/ellipsis.svg
    icons/eye-off.svg
    icons/eye.svg
    icons/file-archive.svg
    icons/file-text.svg
    icons/files.svg
    icons/folder-input.svg
    icons/folder-plus.svg
    icons/folder-sync.svg
    icons/folder.svg
    icons/funnel.svg
    icons/hard-drive.svg
    icons/images.svg
    icons/info.svg
    icons/keyboard.svg
    icons/layers.svg
    icons/layout-grid.svg
    icons/list-plus.svg
    icons/list.svg
    icons/log-out.svg
    icons/monitor.svg
    icons/moon.svg
    icons/package-open.svg
    icons/panel-top.svg
    icons/pencil.svg
    icons/puzzle.svg
    icons/refresh-cw.svg
    icons/ruler.svg
    icons/scan-search.svg
    icons/scan.svg
    icons/search.svg
    icons/square-terminal.svg
    icons/square.svg
    icons/sun.svg
    icons/text-cursor-input.svg
    icons/text-search.svg
    icons/trash-2.svg
    icons/x.svg)
