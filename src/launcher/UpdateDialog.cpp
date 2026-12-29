#include "UpdateDialog.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <cwchar>

namespace vtupdate
{
    namespace
    {
        constexpr UINT WM_RECEIVED = WM_APP + 1;   // byte scaricati finora (wParam)
        constexpr UINT WM_INSTALLING = WM_APP + 2; // installer partito
        constexpr UINT WM_FINISHED = WM_APP + 3;   // il thread di lavoro ha finito: esito in m_failure
        constexpr int kBarSteps = 1000;

        // Misure a 96 DPI
        constexpr int kWidth = 470;
        constexpr int kMargin = 24;
        constexpr int kIcon = 32;
        constexpr int kTextLeft = kMargin + kIcon + 16;
        constexpr int kFooter = 64;
        constexpr int kButtonHeight = 32;
        constexpr int kButtonMinWidth = 112;
        constexpr int kButtonPadding = 10; // sopra e sotto il testo, insieme
        constexpr int kButtonGap = 8;

        void Replace(HFONT& font, HFONT with)
        {
            if (font)
            {
                DeleteObject(font);
            }
            font = with;
        }

        void Replace(HBRUSH& brush, HBRUSH with)
        {
            if (brush)
            {
                DeleteObject(brush);
            }
            brush = with;
        }

        void Replace(HICON& icon, int size)
        {
            if (icon)
            {
                DestroyIcon(icon);
                icon = nullptr;
            }
            if (size > 0)
            {
                LoadIconWithScaleDown(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), size, size, &icon); // l'icona dell'app
            }
        }

        // "1,2" (MB, nella lingua dell'app)
        std::wstring Megabytes(ULONGLONG bytes, bool italian)
        {
            wchar_t text[32]{};
            swprintf_s(text, L"%.1f", static_cast<double>(bytes) / (1024 * 1024));
            if (wchar_t* point = italian ? wcschr(text, L'.') : nullptr)
            {
                *point = L',';
            }
            return text;
        }
    }

    UpdateDialog::UpdateDialog(App const& app, Release const& release, std::wstring version, std::wstring page, Install install, std::function<void()> cancel) :
        m_app(app), m_release(release), m_version(std::move(version)), m_page(std::move(page)), m_install(std::move(install)), m_cancel(std::move(cancel))
    {
    }

    UpdateDialog::~UpdateDialog()
    {
        Replace(m_font, nullptr);
        Replace(m_headingFont, nullptr);
        Replace(m_contentBrush, nullptr);
        Replace(m_footerBrush, nullptr);
        Replace(m_picture, 0);
        Replace(m_bigIcon, 0);
        Replace(m_smallIcon, 0);
    }

    void UpdateDialog::Show(bool activate, HANDLE stop, HANDLE front)
    {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE); // (per aprire la pagina nel browser)
        const INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_LINK_CLASS };
        InitCommonControlsEx(&controls);

        // Modello vuoto: i controlli, con le loro misure, li mette OnInit.
        struct alignas(DWORD) Template
        {
            DLGTEMPLATE header{};
            WORD menu = 0;
            WORD windowClass = 0;
            WORD title = 0;
        } blank;
        blank.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        if (CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &blank.header, nullptr, DialogProc, reinterpret_cast<LPARAM>(this)))
        {
            Center();
            // Davanti alle altre finestre, ma la tastiera resta dov'è.
            constexpr UINT kKeep = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
            SetWindowPos(m_window, HWND_TOPMOST, 0, 0, 0, 0, kKeep | SWP_SHOWWINDOW);
            SetWindowPos(m_window, HWND_NOTOPMOST, 0, 0, 0, 0, kKeep);
            if (activate)
            {
                SetForegroundWindow(m_window);
            }
            const HANDLE events[] = { stop, front };
            while (!m_closed)
            {
                const DWORD event = MsgWaitForMultipleObjectsEx(ARRAYSIZE(events), events, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (event == WAIT_OBJECT_0 || event == WAIT_FAILED)
                {
                    break;
                }
                if (event == WAIT_OBJECT_0 + 1)
                {
                    SetForegroundWindow(m_window);
                    continue;
                }
                MSG message;
                while (!m_closed && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                {
                    if (!IsDialogMessageW(m_window, &message))
                    {
                        TranslateMessage(&message);
                        DispatchMessageW(&message);
                    }
                }
            }
            if (m_worker.joinable())
            {
                CancelDownload();
                m_worker.join();
            }
            DestroyWindow(m_window);
        }
        if (SUCCEEDED(com))
        {
            CoUninitialize();
        }
    }

    INT_PTR CALLBACK UpdateDialog::DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_INITDIALOG)
        {
            auto* const self = reinterpret_cast<UpdateDialog*>(lParam);
            self->m_window = window;
            SetWindowLongPtrW(window, DWLP_USER, lParam);
            self->OnInit();
            return FALSE; // (la tastiera ci va solo quando la finestra si attiva: sul primo controllo, "Aggiorna ora")
        }
        auto* const self = reinterpret_cast<UpdateDialog*>(GetWindowLongPtrW(window, DWLP_USER));
        return self ? self->OnMessage(message, wParam, lParam) : FALSE;
    }

    INT_PTR UpdateDialog::OnMessage(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_ERASEBKGND:
            Paint(reinterpret_cast<HDC>(wParam));
            SetWindowLongPtrW(m_window, DWLP_MSGRESULT, TRUE);
            return TRUE;

        case WM_CTLCOLORSTATIC:
            SetTextColor(reinterpret_cast<HDC>(wParam), reinterpret_cast<HWND>(lParam) == m_link ? m_colors.link : m_colors.text);
            SetBkColor(reinterpret_cast<HDC>(wParam), m_colors.content);
            return reinterpret_cast<INT_PTR>(m_contentBrush);

        case WM_CTLCOLORBTN:
            return reinterpret_cast<INT_PTR>(m_footerBrush); // dietro gli angoli tondi

        case WM_COMMAND:
            // Invio ed Esc arrivano qui come i pulsanti, anche quando non si vedono.
            if (LOWORD(wParam) == IDOK && (m_state == State::Ask || m_state == State::Error))
            {
                StartInstall();
            }
            else if (LOWORD(wParam) == IDCANCEL && m_state == State::Download)
            {
                CancelDownload();
            }
            else if (LOWORD(wParam) == IDCANCEL && m_state != State::Install)
            {
                m_closed = true;
            }
            return TRUE;

        case WM_CLOSE:
            // Uno scaricamento si annulla; un'installazione no, e la finestra resta finché non riparte l'app.
            m_closed = m_state == State::Download ? CancelDownload() : m_state != State::Install;
            return TRUE;

        case WM_NOTIFY:
        {
            const auto* const header = reinterpret_cast<const NMHDR*>(lParam);
            if (header->hwndFrom == m_link && (header->code == NM_CLICK || header->code == NM_RETURN))
            {
                ShellExecuteW(m_window, L"open", m_page.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return TRUE;
            }
            return FALSE;
        }

        case WM_RECEIVED:
            OnReceived(wParam);
            return TRUE;

        case WM_INSTALLING:
            SetState(State::Install);
            return TRUE;

        case WM_FINISHED:
            m_worker.join();
            if (!m_failure.empty())
            {
                SetState(State::Error);
            }
            else if (m_state == State::Install)
            {
                m_closed = true;
            }
            else
            {
                SetState(State::Ask); // annullato: si può ancora scegliere
            }
            return TRUE;

        case WM_SETTINGCHANGE:
        case WM_SYSCOLORCHANGE:
            ApplyTheme();
            return FALSE;

        case WM_DPICHANGED:
            m_dpi = HIWORD(wParam);
            m_footerTop = 0;
            MakeFontsAndIcons();
            Layout();
            if (const auto* const suggested = reinterpret_cast<const RECT*>(lParam))
            {
                SetWindowPos(m_window, nullptr, suggested->left, suggested->top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return TRUE;

        default:
            return FALSE;
        }
    }

    void UpdateDialog::OnInit()
    {
        const auto add = [this](const wchar_t* windowClass, DWORD style, int id) {
            return CreateWindowExW(0, windowClass, L"", WS_CHILD | style, 0, 0, 0, 0, m_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   GetModuleHandleW(nullptr), nullptr);
        };
        // Nell'ordine in cui si leggono e in cui Tab li percorre: per primo il pulsante predefinito.
        m_heading = add(WC_STATICW, WS_VISIBLE | SS_NOPREFIX, 100);
        m_text = add(WC_STATICW, WS_VISIBLE | SS_NOPREFIX, 101);
        m_bar = add(PROGRESS_CLASSW, PBS_SMOOTH, 102);
        m_notes = add(WC_STATICW, SS_NOPREFIX, 103);
        m_yes = add(WC_BUTTONW, WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK);
        m_no = add(WC_BUTTONW, WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL);
        m_link = add(WC_LINK, WS_TABSTOP, 104);
        SendMessageW(m_bar, PBM_SETRANGE32, 0, kBarSteps);

        SetWindowTextW(m_window, m_app.title.c_str());
        m_dpi = GetDpiForWindow(m_window);
        MakeFontsAndIcons();
        ApplyTheme();
        SetState(State::Ask);
    }

    void UpdateDialog::SetState(State state)
    {
        m_state = state;
        std::wstring heading;
        std::wstring text;
        const wchar_t* link = nullptr;
        const wchar_t* yes = nullptr;
        const wchar_t* no = nullptr;
        switch (state)
        {
        case State::Ask:
            heading = m_app.italian ? L"È disponibile la versione " + m_release.version : L"Version " + m_release.version + L" is available";
            text = m_app.italian ? L"Ora hai la " + m_version + L". Le finestre aperte restano aperte."
                                 : L"You have version " + m_version + L". Your open windows stay open.";
            link = m_app.Tr(L"See everything that's new", L"Leggi tutte le novità");
            yes = m_app.Tr(L"Update now", L"Aggiorna ora");
            no = m_app.Tr(L"Later", L"Più tardi");
            break;
        case State::Download:
            heading = m_app.Tr(L"Downloading version ", L"Scarico la versione ") + m_release.version + L"\x2026";
            no = m_app.Tr(L"Cancel", L"Annulla");
            break;
        case State::Install:
            heading = m_app.Tr(L"Installing version ", L"Installo la versione ") + m_release.version + L"\x2026";
            text = m_app.Tr(L"The app closes and starts again by itself in a few seconds.", L"L'app si chiude e riparte da sola fra qualche secondo.");
            break;
        case State::Error:
            heading = m_app.Tr(L"The update didn't work", L"Aggiornamento non riuscito");
            text = m_failure;
            link = m_app.Tr(L"Download it from the website", L"Scaricalo dal sito");
            yes = m_app.Tr(L"Try again", L"Riprova");
            no = m_app.Tr(L"Close", L"Chiudi");
            break;
        }

        const auto show = [](HWND control, bool visible) { ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE); };
        const bool notes = state == State::Ask && !m_release.notes.empty();
        SetWindowTextW(m_heading, heading.c_str());
        SetWindowTextW(m_text, text.c_str());
        SetWindowTextW(m_notes, notes ? (m_app.Tr(L"What's new: ", L"Novità: ") + m_release.notes).c_str() : L"");
        show(m_notes, notes);
        show(m_bar, state == State::Download || state == State::Install);
        show(m_link, link != nullptr);
        if (link)
        {
            SetWindowTextW(m_link, (std::wstring(L"<a>") + link + L"</a>").c_str());
            LITEM item{ LIF_ITEMINDEX | LIF_STATE };
            item.state = LIS_DEFAULTCOLORS; // il colore lo dà WM_CTLCOLORSTATIC (quello fisso non si legge sullo scuro)
            item.stateMask = LIS_DEFAULTCOLORS;
            SendMessageW(m_link, LM_SETITEM, 0, reinterpret_cast<LPARAM>(&item));
        }
        for (auto const& [button, label] : { std::pair{ m_yes, yes }, std::pair{ m_no, no } })
        {
            show(button, label != nullptr);
            if (label)
            {
                SetWindowTextW(button, label);
            }
        }
        EnableMenuItem(GetSystemMenu(m_window, FALSE), SC_CLOSE, MF_BYCOMMAND | (state == State::Install ? MF_GRAYED : MF_ENABLED));
        if (state == State::Download)
        {
            OnReceived(0);
        }
        Layout();
        if (GetActiveWindow() == m_window)
        {
            // Mentre scarica la tastiera sta sul titolo (che un lettore di schermo legge): un secondo Invio non annulla.
            SendMessageW(m_window, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(yes ? m_yes : m_heading), TRUE);
        }
    }

    void UpdateDialog::OnReceived(ULONGLONG received)
    {
        if (m_state != State::Download)
        {
            return;
        }
        SendMessageW(m_bar, PBM_SETPOS, static_cast<WPARAM>(received * kBarSteps / m_release.size), 0);
        const std::wstring text = Megabytes(received, m_app.italian) + m_app.Tr(L" of ", L" di ") + Megabytes(m_release.size, m_app.italian) + L" MB";
        wchar_t shown[64]{};
        GetWindowTextW(m_text, shown, ARRAYSIZE(shown));
        if (text != shown)
        {
            SetWindowTextW(m_text, text.c_str());
        }
    }

    void UpdateDialog::StartInstall()
    {
        SetState(State::Download);
        m_turn = Turn::Open;
        m_worker = std::thread([this] {
            const auto progress = [this](ULONGLONG received) { PostMessageW(m_window, WM_RECEIVED, static_cast<WPARAM>(received), 0); };
            const auto installing = [this] {
                Turn turn = Turn::Open;
                return m_turn.compare_exchange_strong(turn, Turn::Installing) && PostMessageW(m_window, WM_INSTALLING, 0, 0);
            };
            m_failure = m_install(progress, installing);
            PostMessageW(m_window, WM_FINISHED, 0, 0);
        });
    }

    // Annulla lo scaricamento in corso; false se è tardi, perché l'installer sta partendo.
    bool UpdateDialog::CancelDownload()
    {
        Turn turn = Turn::Open;
        if (!m_turn.compare_exchange_strong(turn, Turn::Cancelled) && turn == Turn::Installing)
        {
            return false;
        }
        m_cancel();
        return true;
    }

    void UpdateDialog::MakeFontsAndIcons()
    {
        // Il carattere dei messaggi di Windows, che segue la dimensione del testo scelta in Impostazioni, un po' più grande.
        NONCLIENTMETRICSW metrics{ sizeof(metrics) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, m_dpi);
        LOGFONTW font = metrics.lfMessageFont;
        const LONG height = font.lfHeight;
        font.lfHeight = MulDiv(height, 14, 12);
        Replace(m_font, CreateFontIndirectW(&font));
        font.lfHeight = MulDiv(height, 20, 12);
        font.lfWeight = FW_SEMIBOLD;
        Replace(m_headingFont, CreateFontIndirectW(&font));
        for (const HWND control : { m_text, m_notes, m_link, m_yes, m_no })
        {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
        }
        SendMessageW(m_heading, WM_SETFONT, reinterpret_cast<WPARAM>(m_headingFont), FALSE);

        Replace(m_picture, Px(kIcon));
        Replace(m_bigIcon, GetSystemMetricsForDpi(SM_CXICON, m_dpi));
        Replace(m_smallIcon, GetSystemMetricsForDpi(SM_CXSMICON, m_dpi));
        SendMessageW(m_window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(m_bigIcon));
        SendMessageW(m_window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(m_smallIcon));
    }

    void UpdateDialog::ApplyTheme()
    {
        HIGHCONTRASTW contrast{ sizeof(contrast) };
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON);
        DWORD light = 1;
        DWORD size = sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr,
                     &light, &size);
        const bool dark = !highContrast && light == 0;
        if (highContrast)
        {
            const COLORREF window = GetSysColor(COLOR_WINDOW);
            const COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
            m_colors = { window, window, text, text, GetSysColor(COLOR_HOTLIGHT), GetSysColor(COLOR_HIGHLIGHT), window };
        }
        else if (dark)
        {
            // Quelli delle finestre di dialogo di Windows 11, con l'azzurro del suo tema scuro.
            m_colors = { RGB(0x2B, 0x2B, 0x2B), RGB(0x20, 0x20, 0x20), RGB(0x1D, 0x1D, 0x1D), RGB(0xFF, 0xFF, 0xFF),
                         RGB(0x4C, 0xC2, 0xFF), RGB(0x4C, 0xC2, 0xFF), RGB(0x50, 0x50, 0x50) };
        }
        else
        {
            m_colors = { RGB(0xFF, 0xFF, 0xFF), RGB(0xF3, 0xF3, 0xF3), RGB(0xE5, 0xE5, 0xE5), RGB(0x1A, 0x1A, 0x1A),
                         RGB(0x00, 0x5F, 0xB8), RGB(0x00, 0x67, 0xC0), RGB(0xDD, 0xDD, 0xDD) };
        }
        Replace(m_contentBrush, CreateSolidBrush(m_colors.content));
        Replace(m_footerBrush, CreateSolidBrush(m_colors.footer));

        const BOOL darkFrame = dark;
        DwmSetWindowAttribute(m_window, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkFrame, sizeof(darkFrame));
        for (const HWND button : { m_yes, m_no })
        {
            SetWindowTheme(button, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        }
        SetWindowTheme(m_bar, L"", L""); // senza tema i suoi colori si possono scegliere
        SetWindowLongPtrW(m_bar, GWL_EXSTYLE, GetWindowLongPtrW(m_bar, GWL_EXSTYLE) & ~static_cast<LONG_PTR>(WS_EX_STATICEDGE | WS_EX_CLIENTEDGE));
        SendMessageW(m_bar, PBM_SETBARCOLOR, 0, static_cast<LPARAM>(m_colors.bar));
        SendMessageW(m_bar, PBM_SETBKCOLOR, 0, static_cast<LPARAM>(m_colors.track));
        RedrawWindow(m_window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void UpdateDialog::Layout()
    {
        const int width = Px(kWidth);
        const int left = Px(kTextLeft);
        const int textWidth = width - left - Px(kMargin);
        const HDC dc = GetDC(m_window);
        const HGDIOBJ previous = GetCurrentObject(dc, OBJ_FONT);
        const auto measure = [&](HWND control, HFONT font, int maxWidth) {
            wchar_t text[1024]{};
            GetWindowTextW(control, text, ARRAYSIZE(text));
            SelectObject(dc, font);
            RECT rect{ 0, 0, maxWidth, 0 };
            DrawTextW(dc, text, -1, &rect, DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX);
            return SIZE{ rect.right, rect.bottom };
        };
        const auto place = [](HWND control, int x, int y, int w, int h) { SetWindowPos(control, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE); };
        const auto shown = [](HWND control) { return (GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0; };

        int y = Px(20);
        const int headingHeight = measure(m_heading, m_headingFont, textWidth).cy;
        place(m_heading, left, y, textWidth, headingHeight);
        y += headingHeight + Px(6);
        const int textHeight = measure(m_text, m_font, textWidth).cy;
        place(m_text, left, y, textWidth, textHeight);
        y += textHeight;
        if (shown(m_bar))
        {
            y += Px(14);
            place(m_bar, left, y, textWidth, Px(4));
            y += Px(4);
        }
        if (shown(m_notes))
        {
            y += Px(12);
            const int notesHeight = measure(m_notes, m_font, textWidth).cy;
            place(m_notes, left, y, textWidth, notesHeight);
            y += notesHeight;
        }
        if (shown(m_link))
        {
            y += Px(12);
            SIZE ideal{};
            SendMessageW(m_link, LM_GETIDEALSIZE, static_cast<WPARAM>(textWidth), reinterpret_cast<LPARAM>(&ideal));
            place(m_link, left, y, ideal.cx, ideal.cy);
            y += ideal.cy;
        }
        m_footerTop = std::max(m_footerTop, y + Px(20));

        // Con il testo di Windows ingrandito (Impostazioni > Accessibilità) crescono anche i pulsanti.
        TEXTMETRICW font{};
        SelectObject(dc, m_font);
        GetTextMetricsW(dc, &font);
        const int buttonHeight = std::max(Px(kButtonHeight), static_cast<int>(font.tmHeight) + Px(kButtonPadding));
        const int above = Px((kFooter - kButtonHeight) / 2);
        int right = width - Px(kMargin);
        for (const HWND button : { m_no, m_yes })
        {
            if (shown(button))
            {
                const int buttonWidth = std::max(Px(kButtonMinWidth), static_cast<int>(measure(button, m_font, width).cx) + Px(32));
                place(button, right - buttonWidth, m_footerTop + above, buttonWidth, buttonHeight);
                right -= buttonWidth + Px(kButtonGap);
            }
        }
        SelectObject(dc, previous);
        ReleaseDC(m_window, dc);

        RECT frame{ 0, 0, width, m_footerTop + buttonHeight + 2 * above };
        AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(m_window, GWL_STYLE)), FALSE,
                                 static_cast<DWORD>(GetWindowLongPtrW(m_window, GWL_EXSTYLE)), m_dpi);
        SetWindowPos(m_window, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RedrawWindow(m_window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    // Al centro dello schermo dove si sta lavorando (quello del puntatore).
    void UpdateDialog::Center() const
    {
        POINT pointer{};
        GetCursorPos(&pointer);
        MONITORINFO monitor{ sizeof(monitor) };
        GetMonitorInfoW(MonitorFromPoint(pointer, MONITOR_DEFAULTTOPRIMARY), &monitor);
        RECT const& work = monitor.rcWork;
        // Due volte: arrivando su uno schermo con un'altra scala la finestra cambia misura (WM_DPICHANGED).
        for (int i = 0; i < 2; ++i)
        {
            RECT window{};
            GetWindowRect(m_window, &window);
            SetWindowPos(m_window, nullptr, (work.left + work.right - (window.right - window.left)) / 2,
                         (work.top + work.bottom - (window.bottom - window.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    void UpdateDialog::Paint(HDC dc) const
    {
        RECT content{};
        GetClientRect(m_window, &content);
        RECT footer = content;
        content.bottom = footer.top = m_footerTop;
        FillRect(dc, &content, m_contentBrush);
        FillRect(dc, &footer, m_footerBrush);
        footer.bottom = footer.top + Px(1);
        SetDCBrushColor(dc, m_colors.line);
        FillRect(dc, &footer, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        DrawIconEx(dc, Px(kMargin), Px(20), m_picture, Px(kIcon), Px(kIcon), 0, nullptr, DI_NORMAL);
    }
}
