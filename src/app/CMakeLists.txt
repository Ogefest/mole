# The Qt Quick half of the shell, in a library rather than in the executable so
# the headless harness can load the same thing the window does. Without this a
# provider could be registered in main.cpp, exercised by nothing, and wrong.
add_library(mole_shell STATIC
    ThumbnailImageProvider.h
    ThumbnailImageProvider.cpp
)
target_include_directories(mole_shell PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mole_shell
    PUBLIC mole_ui Qt6::Quick
    PRIVATE mole_flags)

qt_add_executable(mole
    main.cpp
    SessionLog.cpp
    SingleInstance.cpp
    SessionLog.h
)
target_link_libraries(mole PRIVATE mole_shell)

# Exported symbols, so the backtrace written when the program crashes carries
# function names rather than bare addresses.
set_target_properties(mole PROPERTIES ENABLE_EXPORTS ON)

# QML lives in its own module so the views are addressable by url, which is how
# a feature points the shell at its tab body. RESOURCE_PREFIX is set explicitly
# because its default changed after Qt 6.4.
# Listed rather than globbed: a glob is evaluated when CMake runs, so a new file
# would not trigger a reconfigure and would go missing until somebody noticed.
#
# The check underneath is what makes the list safe. The tests build their own
# copy of this directory with a glob, at the same resource prefix, so a file can
# exist, be exercised by fifty-seven green tests, and still be absent from the
# application -- which is exactly how ui/UnlockBand.qml shipped a window that
# could not load. An omission is an ordinary slip; a build where the slip is
# invisible to every test is the thing worth fixing.
set(MOLE_QML_FILES
    ui/Main.qml
    ui/AppMenu.qml
    ui/CommandPalette.qml
    ui/CompressDialog.qml
    ui/ExtractDialog.qml
    ui/DriveActionResult.qml
    ui/TargetList.qml
    ui/ConfirmButtons.qml
    ui/ActionButton.qml
    ui/Icon.qml
    ui/Ribbon.qml
    ui/DimVeil.qml
    ui/Toast.qml
    ui/MoleDialog.qml
    ui/MoleMenu.qml
    ui/SingleFieldDialog.qml
    ui/Sidebar.qml
    ui/UnlockDialog.qml
    ui/ArchivePassphraseDialog.qml
    ui/TaskStrip.qml
    ui/FilePane.qml
    ui/RepositoryBand.qml
    ui/GitMark.qml
    ui/LinkMark.qml
    ui/LinkTip.qml
    ui/Picker.qml
    ui/PopupGround.qml
    ui/FormField.qml
    ui/BrowserView.qml
    ui/LiveSearchView.qml
    ui/SearchCriteria.qml
    ui/SearchResultList.qml
    ui/ResultFacets.qml
    ui/FacetChip.qml
    ui/TextPreview.qml
    ui/HexPreview.qml
    ui/DetailsList.qml
    ui/PreviewView.qml
    ui/ImagePreview.qml
    ui/ScrollWheel.qml
    ui/ImageScanOption.qml
    ui/PdfPreview.qml
    ui/TablePreview.qml
    ui/JsonLinesPreview.qml
    ui/FileInfoPreview.qml
    ui/AnalysisView.qml
    ui/AutomationView.qml
    ui/AlertsView.qml
    ui/ViewerKeys.qml
    ui/ReportsView.qml
    ui/IndexesView.qml
    ui/DataGrid.qml
    ui/SqlitePreview.qml
    ui/ParquetPreview.qml
    ui/VideoPreview.qml
    ui/FileSetsView.qml
    ui/BulkRenameView.qml
    ui/DuplicatesView.qml
    ui/SyncView.qml
    ui/TerminalPanel.qml
    ui/DrivesDialog.qml
)

# Configure fails rather than the window failing to open. CONFIGURE_DEPENDS so
# that adding a file re-runs this check without anybody having to remember.
file(GLOB MOLE_QML_ON_DISK CONFIGURE_DEPENDS
     RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "ui/*.qml")
set(MOLE_QML_MISSING "")
foreach(qml IN LISTS MOLE_QML_ON_DISK)
    if(NOT qml IN_LIST MOLE_QML_FILES)
        list(APPEND MOLE_QML_MISSING ${qml})
    endif()
endforeach()
if(MOLE_QML_MISSING)
    message(FATAL_ERROR
        "These QML files are in src/app/ui but not in MOLE_QML_FILES, so the "
        "application would be built without them and the window would fail to "
        "load:\n  ${MOLE_QML_MISSING}\n"
        "Add them to the list in src/app/CMakeLists.txt.")
endif()

# The same shape of check, for the same reason. ADR-0010 replaced the standard
# button pair with ui/ConfirmButtons.qml and converted the dialogs that existed
# then -- and predicted in writing that a dialog written later would go back to
# two identical labels. Three did, one of them offering to delete history that
# cannot be recovered on a button labelled "Ok". The footer is opt-in, nothing
# fails when a dialog does not reach for it, and nobody was watching.
#
# So the window has no use for `standardButtons` at all: every dialog says which
# button acts and where the keyboard is, and a single-button one uses the same
# footer with `dismissOnly`. A grep is enough; it does not need to parse QML.
set(MOLE_QML_STANDARD_BUTTONS "")
foreach(qml IN LISTS MOLE_QML_ON_DISK)
    # Anything before it on the line, as long as none of it is a comment: a
    # dialog written on one line is still a dialog. `[^/]*` is what excludes
    # `//`, which is why this file's own prose about it does not trip the check.
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${qml}" offending
         REGEX "^[^/]*standardButtons[ \t]*:")
    if(offending)
        list(APPEND MOLE_QML_STANDARD_BUTTONS ${qml})
    endif()
endforeach()
if(MOLE_QML_STANDARD_BUTTONS)
    message(FATAL_ERROR
        "These QML files set `standardButtons`, which renders as flat labels of "
        "the same weight and colour with the keyboard on neither:\n"
        "  ${MOLE_QML_STANDARD_BUTTONS}\n"
        "Use ui/ConfirmButtons.qml as the dialog's footer instead -- with "
        "`dismissOnly: true` when there is only something to say. See "
        "docs/adr/0010-telling-the-two-buttons-apart.md. If a dialog genuinely "
        "needs an arrangement the footer cannot express, widen the footer and "
        "amend that ADR rather than working around this check.")
endif()

# And once more, for the veil behind a popup. Qt's Material style sets
# `Overlay.modal` on each control rather than on the window, so the window-level
# fallback is never reached and every popup has to name its own -- which means a
# popup written later goes back to Qt's dim, `#99fafafa`, near-white at sixty
# percent. Over this interface that is a wash rather than a scrim: the sidebar and
# the listing behind a dialog go pale grey, and the whole window reads as a fade
# that stopped part way. That is MOLE-128, and nothing about it is visible to
# whoever writes the nineteenth dialog. So the build says so.
#
# A grep is enough, as above: a file that declares a popup declares a veil --
# unless what it declares is one of *this directory's own* components, which
# carries its veil where it is defined. `MoleDialog`, `MoleMenu` and `Toast` are the
# three that exist to hold these lines once, and a `DrivesDialog {` in Main.qml is an
# instance of a file that has already been checked here. That distinction is what
# the check has to make, or the component that removes the paste fails the rule
# the paste existed to satisfy. See MOLE-398.
#
# The local type names come from the file names, so a component added later joins
# this by existing.
set(MOLE_QML_LOCAL_TYPES "")
foreach(qml IN LISTS MOLE_QML_ON_DISK)
    get_filename_component(mole_qml_type "${qml}" NAME_WE)
    list(APPEND MOLE_QML_LOCAL_TYPES "${mole_qml_type}")
endforeach()

set(MOLE_QML_UNVEILED "")
foreach(qml IN LISTS MOLE_QML_ON_DISK)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${qml}" popups
         REGEX "^[^/]*[A-Za-z]*(Dialog|Popup|Menu|Drawer)[ 	]*\{")
    # And a type the file defines for itself, `component SectionMenu: MoleMenu {`: the
    # line that defines it is one of these lines, and says what it is built on.
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${qml}" components
         REGEX "^[ 	]*component[ 	]+[A-Za-z]+[ 	]*:")
    list(TRANSFORM components REPLACE "^[ 	]*component[ 	]+([A-Za-z]+).*$" "\\1")
    set(mole_qml_raw_popup FALSE)
    foreach(line IN LISTS popups)
        string(REGEX MATCH "([A-Za-z]+)[ 	]*\{" mole_qml_opener "${line}")
        set(mole_qml_type "${CMAKE_MATCH_1}")
        if(NOT mole_qml_type IN_LIST MOLE_QML_LOCAL_TYPES AND NOT mole_qml_type IN_LIST components)
            set(mole_qml_raw_popup TRUE)
        endif()
    endforeach()
    if(mole_qml_raw_popup)
        file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${qml}" veiled
             REGEX "^[^/]*Overlay\.modal[ 	]*:")
        if(NOT veiled)
            list(APPEND MOLE_QML_UNVEILED ${qml})
        endif()
    endif()
endforeach()
if(MOLE_QML_UNVEILED)
    message(FATAL_ERROR
        "These QML files declare a dialog, popup or menu and do not say what dims "
        "the window behind it:\n"
        "  ${MOLE_QML_UNVEILED}\n"
        "Add `Overlay.modal: DimVeil {}` and `Overlay.modeless: DimVeil {}` to "
        "each one -- see ui/DimVeil.qml for why Qt's own dim washes this "
        "interface out, and tst_Walkthrough for the pixel that proves it.")
endif()

qt_add_qml_module(mole
    URI Mole
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    QML_FILES ${MOLE_QML_FILES}
)

target_link_libraries(mole
    PRIVATE
        mole_builtin
        Qt6::Quick
        Qt6::Network
        Qt6::QuickControls2
        mole_flags)

set_target_properties(mole PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

if(MOLE_HAVE_ARCHIVE_PLUGIN)
    add_dependencies(mole mole_plugin_archive)
endif()
