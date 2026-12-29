#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace npx
{
    struct NotepadProcess
    {
        DWORD pid = 0;
        std::wstring imagePath;
    };

    // Processi Notepad (versione Store) in esecuzione.
    std::vector<NotepadProcess> FindNotepadProcesses();

    // C'è già una VTabsNotepadMod.dll (di qualunque versione) nel processo? Unknown se l'elenco dei moduli non si è potuto
    // leggere (processo che sta caricando moduli, accesso negato).
    enum class ModState
    {
        Loaded,
        NotLoaded,
        Unknown,
    };
    // (path: se c'è, da dove è stata caricata)
    ModState GetModState(DWORD pid, std::wstring* path = nullptr);

    // Copia la DLL della mod in %LOCALAPPDATA%\VTabsNotepad\runtime\<stamp>\ e restituisce il percorso
    // della copia: così la build originale non resta bloccata finché Notepad è aperto.
    std::wstring PrepareModDll(const std::wstring& sourceDll);

    // Inietta la DLL nel processo (CreateRemoteThread + LoadLibraryW).
    // In caso di errore restituisce false e descrive il problema in 'error'.
    bool InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring& error);
}
