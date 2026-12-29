cmake_minimum_required(VERSION 3.25)

# Il numero di versione si scrive solo nel file dell'installer: da lì arriva all'app e alla mod (Version.h).
file(STRINGS installer/VTabsNotepad.iss npx_version_line REGEX "^#define AppVersion ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" npx_version "${npx_version_line}")
project(VTabsNotepad VERSION ${npx_version} LANGUAGES CXX RC)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS installer/VTabsNotepad.iss)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "VTabsNotepad va compilato a 64 bit (x64): il Blocco note è un processo x64.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# CRT statica: la DLL gira dentro Notepad, che carica la propria versione del VC runtime.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Proiezioni C++/WinRT per la mod (tools\Generate-Projections.ps1, chiamato da build.ps1).
set(NPX_CPPWINRT_DIR "${CMAKE_BINARY_DIR}/generated/cppwinrt")
configure_file(src/common/Version.h.in generated/Version.h @ONLY)

add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /bigobj /EHsc)

# Codice condiviso tra launcher e mod.
add_library(npx_common STATIC
    src/common/Settings.cpp
    src/common/Shared.cpp)
target_include_directories(npx_common PUBLIC src/common)

# VTabsNotepadMod.dll: iniettata nel Blocco note, modifica la sua interfaccia XAML. MODULE: non esporta niente, quindi niente .lib.
add_library(VTabsNotepadMod MODULE
    src/mod/dllmain.cpp
    src/mod/CaptionButtons.cpp
    src/mod/Discovery.cpp
    src/mod/EditorWidth.cpp
    src/mod/Glass.cpp
    src/mod/Interop.cpp
    src/mod/Log.cpp
    src/mod/ModCore.cpp
    src/mod/PositionPin.cpp
    src/mod/TabColors.cpp
    src/mod/TreeDump.cpp
    src/mod/WindowLayout.cpp
    src/mod/features/BackToTop.cpp
    src/mod/features/ReopenTab.cpp
    src/mod/features/ScrollBarFit.cpp
    src/mod/features/ScrollBarHover.cpp
    src/mod/features/WheelScroll.cpp
    src/mod/features/ScrollRangeFix.cpp
    src/mod/features/VerticalTabs.cpp
    src/mod/VTabsNotepadMod.rc)
target_include_directories(VTabsNotepadMod PRIVATE "${NPX_CPPWINRT_DIR}" "${CMAKE_BINARY_DIR}/generated" src/mod)
target_precompile_headers(VTabsNotepadMod PRIVATE src/mod/pch.h)
# Senza WINRT_NO_SOURCE_LOCATION, C++/WinRT scrive nella DLL i percorsi dei sorgenti sul PC che compila.
target_compile_definitions(VTabsNotepadMod PRIVATE WINRT_NO_SOURCE_LOCATION)
target_link_libraries(VTabsNotepadMod PRIVATE npx_common windowsapp comctl32 ole32 oleaut32 user32 shell32 dwmapi uxtheme d2d1 dwrite)

# VTabsNotepad.exe: launcher con icona nella tray.
add_executable(VTabsNotepad WIN32
    src/launcher/main.cpp
    src/launcher/Injector.cpp
    src/launcher/TrayIcon.cpp
    src/launcher/UpdateDialog.cpp
    src/launcher/Updater.cpp
    src/launcher/VTabsNotepad.rc
    src/launcher/VTabsNotepad.manifest)
target_include_directories(VTabsNotepad PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(VTabsNotepad PRIVATE npx_common user32 shell32 gdi32 gdiplus advapi32 ole32 crypt32 comctl32 uxtheme dwmapi winhttp bcrypt version)
# Legge dati dalla rete (update.txt, installer): con Control Flow Guard e lo shadow stack del processore. La mod no: gira nel
# processo del Blocco note, con le sue regole.
target_compile_options(VTabsNotepad PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/guard:cf>)
target_link_options(VTabsNotepad PRIVATE /GUARD:CF /CETCOMPAT)
add_dependencies(VTabsNotepad VTabsNotepadMod)

# Strumento dei test (tools\test): menu contestuale di un elemento via UI Automation.
add_executable(VTabsNotepadUiaTool tools/test/UiaContextMenu.cpp)
set_target_properties(VTabsNotepadUiaTool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")
target_link_libraries(VTabsNotepadUiaTool PRIVATE ole32 oleaut32)
