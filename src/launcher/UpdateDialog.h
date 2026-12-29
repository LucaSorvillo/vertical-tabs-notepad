#pragma once
// La finestra dell'aggiornamento: "È disponibile la versione X", Aggiorna ora o Più tardi. Poi, nella stessa finestra, lo
// scaricamento, l'installazione e l'eventuale errore. (Identica in VTabsExplorer e VTabsNotepad, vedi Updater.h.)
//
// Sono controlli standard di Windows (tastiera, lettori di schermo e dimensione del testo funzionano da sé) con il tema chiaro o
// scuro scelto per le app. Compare davanti alle altre finestre senza prendere la tastiera: un Invio dato mentre si scrive altrove
// non avvia niente.

#include "Updater.h"

namespace vtupdate
{
    class UpdateDialog
    {
    public:
        // Torna il motivo se non riesce; vuoto se l'installer è partito (la tray sta per chiudersi) o se l'utente ha annullato.
        // installing si chiama prima di lanciare l'installer: false se intanto l'utente ha annullato, e allora non lo si lancia.
        using Install = std::function<std::wstring(std::function<void(ULONGLONG)> const& progress, std::function<bool()> const& installing)>;

        // version: quella in uso. page: la pagina della release. cancel ferma lo scaricamento in corso.
        UpdateDialog(App const& app, Release const& release, std::wstring version, std::wstring page, Install install, std::function<void()> cancel);
        ~UpdateDialog();
        UpdateDialog(UpdateDialog const&) = delete;
        UpdateDialog& operator=(UpdateDialog const&) = delete;

        // Mostra la finestra e torna quando si chiude, anche perché si chiude la tray (stop). activate: aperta dal menu, prende la
        // tastiera. front: un altro clic sulla voce del menu, la riporta davanti.
        void Show(bool activate, HANDLE stop, HANDLE front);

    private:
        enum class State
        {
            Ask,
            Download,
            Install,
            Error,
        };

        struct Colors
        {
            COLORREF content; // parte alta
            COLORREF footer;  // fascia dei pulsanti
            COLORREF line;    // fra le due
            COLORREF text;
            COLORREF link;
            COLORREF bar;
            COLORREF track;
        };

        static INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
        INT_PTR OnMessage(UINT message, WPARAM wParam, LPARAM lParam);
        void OnInit();
        void SetState(State state);
        void OnReceived(ULONGLONG received);
        void StartInstall();
        bool CancelDownload();
        void MakeFontsAndIcons();
        void ApplyTheme();
        void Layout();
        void Center() const;
        void Paint(HDC dc) const;
        int Px(int dips) const { return MulDiv(dips, static_cast<int>(m_dpi), USER_DEFAULT_SCREEN_DPI); }

        App const& m_app;
        Release const& m_release;
        const std::wstring m_version;
        const std::wstring m_page;
        const Install m_install;
        const std::function<void()> m_cancel;

        // Fin quando si può annullare: lo decide chi arriva prima fra l'utente e il thread di lavoro.
        enum class Turn
        {
            Open,
            Cancelled,
            Installing,
        };

        State m_state = State::Ask;
        bool m_closed = false;
        std::atomic<Turn> m_turn{ Turn::Open };
        std::thread m_worker;
        std::wstring m_failure; // scritto dal thread di lavoro, letto quando è finito

        UINT m_dpi = USER_DEFAULT_SCREEN_DPI;
        int m_footerTop = 0; // cresce soltanto, così da uno stato all'altro la finestra non balla
        Colors m_colors{};
        HWND m_window = nullptr;
        HWND m_heading = nullptr;
        HWND m_text = nullptr;
        HWND m_notes = nullptr;
        HWND m_link = nullptr;
        HWND m_bar = nullptr;
        HWND m_yes = nullptr; // Aggiorna ora, Riprova
        HWND m_no = nullptr;  // Più tardi, Annulla, Chiudi
        HFONT m_font = nullptr;
        HFONT m_headingFont = nullptr;
        HICON m_picture = nullptr;
        HICON m_bigIcon = nullptr;
        HICON m_smallIcon = nullptr;
        HBRUSH m_contentBrush = nullptr;
        HBRUSH m_footerBrush = nullptr;
    };
}
