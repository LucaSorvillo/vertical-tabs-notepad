#pragma once
// Aggiornamenti dell'app: poco dopo l'avvio della tray si chiede a GitHub qual è l'ultima versione e, se è più nuova di questa,
// compare la finestra "Aggiorna ora / Più tardi" (UpdateDialog.h). "Più tardi" vale fino al prossimo avvio.
//
// Updater.* e UpdateDialog.* sono identici in VTabsExplorer e VTabsNotepad: quello che cambia da un'app all'altra sta in App.
//
// Rete: si scarica update.txt dell'ultima release e, solo se l'utente sceglie di aggiornare, l'installer. Non si manda niente, a
// parte nome e versione dell'app nello User-Agent. Con l'opzione spenta non c'è nessun collegamento.
//
// Sicurezza: update.txt è firmato (tools\New-UpdateFile.ps1) e dice lo SHA-256 dell'installer. La chiave privata non è né nel
// repository né su GitHub: chi entrasse nell'account non potrebbe far installare niente. Senza la firma, o con un file diverso
// da quello descritto, non si esegue nulla.

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace vtupdate
{
    struct App
    {
        std::wstring name;       // "VTabsExplorer": prima riga di update.txt, nome dell'installer, User-Agent
        std::wstring title;      // "Vertical Tabs for File Explorer": titolo della finestra
        std::wstring repository; // "LucaSorvillo/vertical-tabs-explorer"
        std::wstring dataFolder; // %LOCALAPPDATA%\VTabsExplorer
        bool italian = false;    // lingua dei testi
        std::function<void(std::wstring const&)> log;

        const wchar_t* Tr(const wchar_t* inEnglish, const wchar_t* inItalian) const { return italian ? inItalian : inEnglish; }
    };

    struct Release
    {
        std::wstring version;    // "1.9.0"
        std::wstring file;       // "VTabsExplorer-1.9.0-setup.exe"
        ULONGLONG size = 0;
        std::string sha256;      // 64 cifre esadecimali minuscole
        std::wstring notes;      // novità in una riga, nella lingua dell'app
    };

    // Versione di questo eseguibile, es. "1.8.0" (dalle sue risorse).
    std::wstring OwnVersion();

    class Transfer; // uno scaricamento per volta (Updater.cpp)

    class Updater
    {
    public:
        Updater();
        ~Updater();
        Updater(Updater const&) = delete;
        Updater& operator=(Updater const&) = delete;

        // enabled: l'opzione del menu. quiet, dopo un aggiornamento non riuscito: un avviso l'ha già detto, quindi si controlla
        // quasi subito ma la finestra non compare da sola, c'è la voce nel menu.
        void Start(App app, bool enabled, bool quiet);
        void Stop();
        // Accendendo l'opzione si controlla subito, se dall'avvio non lo si è già fatto.
        void SetEnabled(bool enabled);
        // Solo la copia messa dall'installer si aggiorna: una compilata dai sorgenti no, e nel suo menu l'opzione non c'è.
        bool Active() const { return m_active; }
        // La versione più nuova trovata, vuota se non c'è: prima voce del menu della tray, anche dopo "Più tardi".
        std::wstring Available() const;
        // Mostra la finestra, o la porta davanti se c'è già (clic su quella voce).
        void ShowPrompt();

    private:
        enum class Check
        {
            Newer,
            Current,     // questa versione è l'ultima
            Missing,     // l'ultima release non ha update.txt
            Unreachable, // rete assente, o una risposta che non è un update.txt valido
        };

        // Server di prova su questo PC: la sua porta sta in dev-update.txt, nella cartella dei dati (vedi tools\test\Test-Update.ps1).
        // La firma si controlla lo stesso.
        struct Dev
        {
            std::wstring server; // "http://127.0.0.1:<porta>/"; vuoto = GitHub
            DWORD delayMs = 0;
            DWORD retryMs = 0;
        };

        void Run();
        Check CheckNow();
        // Mostra la finestra al momento buono: non sopra un gioco o una presentazione a schermo intero, e una alla volta fra le
        // due app.
        void Prompt();
        void ShowDialog(bool activate);
        // "Aggiorna ora", sul thread di lavoro della finestra: scarica, controlla e lancia l'installer, che chiude questa tray e
        // avvia quella nuova. Torna il motivo se non riesce; vuoto se è riuscito o se l'utente ha annullato. installing: l'installer
        // sta per partire; false se intanto l'utente ha annullato.
        std::wstring Install(Release const& release, std::function<void(ULONGLONG)> const& progress, std::function<bool()> const& installing);
        std::wstring DownloadFolder() const;
        void CleanDownloads() const;
        void Log(std::wstring const& text) const;

        App m_app;
        Dev m_dev;
        std::wstring m_version;
        bool m_active = false;
        bool m_quiet = false;
        std::atomic<bool> m_enabled{ false };
        HANDLE m_stop = nullptr;
        HANDLE m_wake = nullptr;   // opzione cambiata
        HANDLE m_show = nullptr;   // finestra chiesta dal menu
        HANDLE m_prompt = nullptr; // mutex fra le due app: solo chi ce l'ha mostra la finestra da sé
        std::unique_ptr<Transfer> m_transfer;
        std::thread m_thread;
        mutable std::mutex m_lock;
        Release m_release; // la più nuova trovata (sotto m_lock)
    };
}
