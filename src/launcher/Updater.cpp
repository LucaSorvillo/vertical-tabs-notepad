#include "Updater.h"

#include "UpdateDialog.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace vtupdate
{
    namespace
    {
        // Chiave pubblica (X e Y, P-256) che riconosce la firma di update.txt: tools\New-UpdateFile.ps1 -PublicKey.
        constexpr BYTE kPublicKey[64] = {
            0xB4, 0x84, 0xF3, 0xBB, 0x71, 0x76, 0xEC, 0x9D, 0xA4, 0xA4, 0x9B, 0x31, 0x31, 0x9A, 0xB4, 0x66, //
            0x2A, 0x98, 0xB5, 0x83, 0x46, 0xAD, 0xE5, 0x7A, 0x76, 0x45, 0x4A, 0xFE, 0xB9, 0x05, 0xFD, 0xE4, //
            0x7C, 0xEB, 0x47, 0x85, 0x75, 0xF6, 0x6D, 0x3D, 0x0A, 0x1F, 0x55, 0xFF, 0x46, 0x1A, 0xE9, 0x0D, //
            0x7B, 0x85, 0xF6, 0xA9, 0xEC, 0x18, 0xB6, 0xA6, 0xA3, 0x07, 0xC6, 0x38, 0xA5, 0x77, 0x84, 0xED, //
        };

        constexpr DWORD kFirstCheckMs = 15'000; // all'accensione del PC prima parte il resto (e la rete)
        constexpr DWORD kQuietCheckMs = 2'000;  // dopo un aggiornamento non riuscito: l'installer sta finendo, l'avviso rimanda al menu
        // Senza rete si riprova dopo questi intervalli, poi al prossimo avvio.
        constexpr DWORD kRetryMs[] = { 60'000, 3 * 60'000, 10 * 60'000, 30 * 60'000, 60 * 60'000 };
        constexpr DWORD kBusyMs = 3'000; // ogni quanto si guarda se lo schermo intero è finito
        constexpr ULONGLONG kMaxTextBytes = 16 * 1024;
        constexpr ULONGLONG kMaxSetupBytes = 100 * 1024 * 1024;
        constexpr ULONGLONG kOpenMs = 5'000; // un file appena scaricato può tenerlo occupato per un po' l'antivirus
        constexpr wchar_t kPromptMutex[] = L"Local\\VTabs.UpdatePrompt"; // lo stesso nelle due app

        // Cartella di questo eseguibile, con la barra finale
        std::wstring ExeFolder()
        {
            wchar_t path[MAX_PATH * 2]{};
            GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
            std::wstring folder = path;
            folder.resize(folder.find_last_of(L'\\') + 1);
            return folder;
        }

        std::wstring FromUtf8(std::string_view text)
        {
            const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            std::wstring wide(static_cast<size_t>(length), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
            return wide;
        }

        // Solo cifre e punti, da due a quattro numeri: "1.9.0". Vuoto se non è una versione.
        std::vector<unsigned long> VersionNumbers(std::wstring_view version)
        {
            std::vector<unsigned long> numbers;
            size_t digits = 0;
            for (const wchar_t c : version)
            {
                if (c >= L'0' && c <= L'9' && digits < 5)
                {
                    if (digits++ == 0)
                    {
                        numbers.push_back(0);
                    }
                    numbers.back() = numbers.back() * 10 + static_cast<unsigned long>(c - L'0');
                }
                else if (c == L'.' && digits > 0)
                {
                    digits = 0;
                }
                else
                {
                    return {};
                }
            }
            return digits > 0 && numbers.size() >= 2 && numbers.size() <= 4 ? numbers : std::vector<unsigned long>{};
        }

        bool IsNewer(std::wstring_view candidate, std::wstring_view current)
        {
            auto a = VersionNumbers(candidate);
            auto b = VersionNumbers(current);
            a.resize(4);
            b.resize(4);
            return a > b;
        }

        class Sha256
        {
        public:
            Sha256() { m_ok = BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &m_hash, nullptr, 0, nullptr, 0, 0)); }
            ~Sha256()
            {
                if (m_hash)
                {
                    BCryptDestroyHash(m_hash);
                }
            }
            Sha256(Sha256 const&) = delete;
            Sha256& operator=(Sha256 const&) = delete;

            void Add(const void* data, size_t size)
            {
                m_ok = m_ok && BCRYPT_SUCCESS(BCryptHashData(m_hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0));
            }
            bool Finish(std::array<BYTE, 32>& digest)
            {
                return m_ok && BCRYPT_SUCCESS(BCryptFinishHash(m_hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
            }

        private:
            BCRYPT_HASH_HANDLE m_hash = nullptr;
            bool m_ok = false;
        };

        // SHA-256 di un file aperto, in cifre esadecimali minuscole. Vuoto, e il motivo in error, se non si riesce a leggere.
        std::string HashOf(HANDLE file, DWORD& error)
        {
            Sha256 hash;
            std::vector<BYTE> buffer(64 * 1024);
            for (DWORD read = 1; read > 0;)
            {
                if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
                {
                    error = GetLastError();
                    return {};
                }
                hash.Add(buffer.data(), read);
            }
            std::array<BYTE, 32> digest{};
            if (!hash.Finish(digest))
            {
                error = ERROR_INTERNAL_ERROR;
                return {};
            }
            static constexpr char kDigits[] = "0123456789abcdef";
            std::string text;
            for (const BYTE b : digest)
            {
                text += kDigits[b >> 4];
                text += kDigits[b & 15];
            }
            return text;
        }

        // true se signature (Base64, e niente dopo) è la firma di text fatta con la chiave privata di chi pubblica.
        bool IsSigned(std::string_view text, std::string_view signature)
        {
            BYTE raw[128]{};
            DWORD rawSize = sizeof(raw);
            if (signature.size() != 88 || // 64 byte in Base64; con altro in fondo la conversione lo ignorerebbe
                !CryptStringToBinaryA(signature.data(), static_cast<DWORD>(signature.size()), CRYPT_STRING_BASE64, raw, &rawSize, nullptr, nullptr) ||
                rawSize != 64)
            {
                return false;
            }
            Sha256 hash;
            hash.Add(text.data(), text.size());
            std::array<BYTE, 32> digest{};
            if (!hash.Finish(digest))
            {
                return false;
            }
            struct
            {
                BCRYPT_ECCKEY_BLOB header;
                BYTE point[64];
            } blob{ { BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32 }, {} };
            memcpy(blob.point, kPublicKey, sizeof(kPublicKey));
            BCRYPT_KEY_HANDLE key = nullptr;
            if (!BCRYPT_SUCCESS(
                    BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0)))
            {
                return false;
            }
            const bool valid = BCRYPT_SUCCESS(BCryptVerifySignature(key, nullptr, digest.data(), static_cast<ULONG>(digest.size()), raw, rawSize, 0));
            BCryptDestroyKey(key);
            return valid;
        }

        // update.txt: righe "chiave valore"; l'ultima è la firma di tutto quello che la precede. why = perché non va bene.
        std::optional<Release> ReadUpdateFile(std::string const& text, App const& app, bool test, const wchar_t*& why)
        {
            static constexpr std::string_view kSignature = "\nsignature ";
            const size_t at = text.rfind(kSignature);
            if (at == std::string::npos)
            {
                why = L"non è un update.txt";
                return std::nullopt;
            }
            const std::string_view body(text.data(), at + 1);
            std::string_view signature(text);
            signature.remove_prefix(at + kSignature.size());
            while (!signature.empty() && (signature.back() == '\n' || signature.back() == '\r'))
            {
                signature.remove_suffix(1);
            }
            if (!IsSigned(body, signature))
            {
                why = L"firma non valida";
                return std::nullopt;
            }

            Release release;
            std::wstring header;
            for (size_t start = 0; start < body.size();)
            {
                const size_t end = body.find('\n', start); // (il corpo finisce sempre con un a capo)
                const std::string_view line = body.substr(start, end - start);
                start = end + 1;
                if (header.empty())
                {
                    header = FromUtf8(line);
                    continue;
                }
                const size_t space = line.find(' ');
                const std::string_view key = line.substr(0, space);
                const std::string_view value = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
                if (key == "version")
                {
                    release.version = FromUtf8(value);
                }
                else if (key == "file")
                {
                    release.file = FromUtf8(value);
                }
                else if (key == "size")
                {
                    release.size = _strtoui64(std::string(value).c_str(), nullptr, 10);
                }
                else if (key == "sha256")
                {
                    release.sha256 = value;
                }
                else if (key == (app.italian ? "notes-it" : "notes-en"))
                {
                    release.notes = FromUtf8(value);
                }
                // (le altre righe si saltano: una versione futura potrà aggiungerne)
            }
            if (header != app.name + (test ? L"-update-test 1" : L"-update 1"))
            {
                why = L"è di un'altra app, o di prova";
                return std::nullopt;
            }
            if (VersionNumbers(release.version).empty() || release.file != app.name + L"-" + release.version + L"-setup.exe" ||
                release.sha256.size() != 64 || release.size == 0 || release.size > kMaxSetupBytes)
            {
                why = L"dati mancanti o non validi";
                return std::nullopt;
            }
            return release;
        }

        struct InternetHandle
        {
            HINTERNET value;
            explicit InternetHandle(HINTERNET handle) : value(handle) {}
            ~InternetHandle()
            {
                if (value)
                {
                    WinHttpCloseHandle(value);
                }
            }
            InternetHandle(InternetHandle const&) = delete;
            InternetHandle& operator=(InternetHandle const&) = delete;
        };
    }

    // GET con WinHTTP asincrono: chi annulla, o chi chiude la tray, non aspetta la rete. (Una richiesta sincrona si fermerebbe solo
    // chiudendola da un altro thread, che la documentazione vieta.)
    class Transfer
    {
    public:
        enum class Result
        {
            Done,
            Missing, // 404
            Failed,
            Cancelled,
        };

        Transfer() :
            m_cancel(CreateEventW(nullptr, TRUE, FALSE, nullptr)), m_ready(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
            m_closed(CreateEventW(nullptr, FALSE, FALSE, nullptr)), m_buffer(64 * 1024)
        {
        }
        ~Transfer()
        {
            CloseHandle(m_cancel);
            CloseHandle(m_ready);
            CloseHandle(m_closed);
        }
        Transfer(Transfer const&) = delete;
        Transfer& operator=(Transfer const&) = delete;

        void Cancel() { SetEvent(m_cancel); }
        // Annullato? Aspetta al più waitMs che lo sia.
        bool Cancelled(DWORD waitMs = 0) const { return WaitForSingleObject(m_cancel, waitMs) == WAIT_OBJECT_0; }
        // Prima di uno scaricamento nuovo: dimentica l'annullamento di quello di prima.
        void Reset() { ResetEvent(m_cancel); }

        // sink riceve i pezzi man mano; se torna false ci si ferma. error = codice di Windows, o lo stato HTTP.
        Result Get(std::wstring const& url, std::wstring const& agent, ULONGLONG maxBytes, std::function<bool(const BYTE*, DWORD)> const& sink, DWORD& error)
        {
            wchar_t host[256]{};
            wchar_t path[1024]{};
            URL_COMPONENTS parts{ sizeof(parts) };
            parts.lpszHostName = host;
            parts.dwHostNameLength = ARRAYSIZE(host);
            parts.lpszUrlPath = path;
            parts.dwUrlPathLength = ARRAYSIZE(path);
            error = 0;
            if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
            {
                error = GetLastError();
                return Result::Failed;
            }
            const InternetHandle session(
                WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
            if (!session.value || !WinHttpSetTimeouts(session.value, 10'000, 10'000, 10'000, 20'000) ||
                WinHttpSetStatusCallback(session.value, OnStatus, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) ==
                    WINHTTP_INVALID_STATUS_CALLBACK)
            {
                error = GetLastError();
                return Result::Failed;
            }
            const InternetHandle connection(WinHttpConnect(session.value, host, parts.nPort, 0));
            const HINTERNET request = connection.value ? WinHttpOpenRequest(connection.value, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                                            parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                                                       : nullptr;
            if (!request)
            {
                error = GetLastError();
                return Result::Failed;
            }
            DWORD_PTR context = reinterpret_cast<DWORD_PTR>(this);
            if (!WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)))
            {
                error = GetLastError();
                WinHttpCloseHandle(request);
                return Result::Failed;
            }
            ResetEvent(m_ready);
            const Result result = Read(request, maxBytes, sink, error);
            WinHttpCloseHandle(request);
            WaitForSingleObject(m_closed, INFINITE); // solo da qui WinHTTP non usa più questo oggetto e il suo buffer
            return result;
        }

    private:
        static void CALLBACK OnStatus(HINTERNET, DWORD_PTR context, DWORD status, void* information, DWORD length)
        {
            auto* const self = reinterpret_cast<Transfer*>(context);
            if (!self)
            {
                return; // sessione e connessione
            }
            switch (status)
            {
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
                self->m_error = 0;
                break;
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
                self->m_error = 0;
                self->m_read = length;
                break;
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
                self->m_error = static_cast<const WINHTTP_ASYNC_RESULT*>(information)->dwError;
                break;
            case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
                SetEvent(self->m_closed); // l'ultimo avviso: poi l'oggetto può sparire
                return;
            default:
                return;
            }
            SetEvent(self->m_ready);
        }

        // Aspetta la fine dell'operazione appena avviata (started = la risposta della funzione di WinHTTP).
        Result Wait(BOOL started, DWORD& error) const
        {
            if (!started)
            {
                error = GetLastError();
                return Result::Failed;
            }
            const HANDLE events[] = { m_cancel, m_ready };
            if (WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
            {
                return Result::Cancelled;
            }
            error = m_error;
            return error == 0 ? Result::Done : Result::Failed;
        }

        Result Read(HINTERNET request, ULONGLONG maxBytes, std::function<bool(const BYTE*, DWORD)> const& sink, DWORD& error)
        {
            // (i rinvii di GitHub al server dei file si seguono da soli; mai da https a http)
            Result result =
                Wait(WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, reinterpret_cast<DWORD_PTR>(this)), error);
            if (result == Result::Done)
            {
                result = Wait(WinHttpReceiveResponse(request, nullptr), error);
            }
            if (result != Result::Done)
            {
                return result;
            }
            DWORD status = 0;
            DWORD size = sizeof(status);
            if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                     WINHTTP_NO_HEADER_INDEX))
            {
                error = GetLastError();
                return Result::Failed;
            }
            if (status != HTTP_STATUS_OK)
            {
                error = status;
                return status == HTTP_STATUS_NOT_FOUND ? Result::Missing : Result::Failed;
            }
            for (ULONGLONG total = 0;;)
            {
                result = Wait(WinHttpReadData(request, m_buffer.data(), static_cast<DWORD>(m_buffer.size()), nullptr), error);
                if (result != Result::Done || m_read == 0)
                {
                    return result;
                }
                total += m_read;
                if (total > maxBytes)
                {
                    error = ERROR_FILE_TOO_LARGE;
                    return Result::Failed;
                }
                if (!sink(m_buffer.data(), m_read))
                {
                    error = GetLastError();
                    return Result::Failed;
                }
            }
        }

        HANDLE m_cancel; // annullato (resta segnalato fino a Reset)
        HANDLE m_ready;  // operazione finita
        HANDLE m_closed; // richiesta chiusa
        std::vector<BYTE> m_buffer;
        // Scritti dal thread di WinHTTP prima di m_ready
        DWORD m_error = 0;
        DWORD m_read = 0;
    };

    std::wstring OwnVersion()
    {
        const HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
        const HGLOBAL loaded = resource ? LoadResource(nullptr, resource) : nullptr;
        const auto* bytes = static_cast<const BYTE*>(loaded ? LockResource(loaded) : nullptr);
        if (!bytes)
        {
            return L"0.0";
        }
        std::vector<BYTE> copy(bytes, bytes + SizeofResource(nullptr, resource)); // (VerQueryValue vuole una copia scrivibile)
        VS_FIXEDFILEINFO* info = nullptr;
        UINT size = 0;
        if (!VerQueryValueW(copy.data(), L"\\", reinterpret_cast<void**>(&info), &size) || !info)
        {
            return L"0.0";
        }
        return std::to_wstring(HIWORD(info->dwProductVersionMS)) + L"." + std::to_wstring(LOWORD(info->dwProductVersionMS)) + L"." +
               std::to_wstring(HIWORD(info->dwProductVersionLS));
    }

    Updater::Updater() : m_transfer(std::make_unique<Transfer>())
    {
    }

    Updater::~Updater()
    {
        Stop();
    }

    void Updater::Log(std::wstring const& text) const
    {
        if (m_app.log)
        {
            m_app.log(L"Aggiornamenti: " + text);
        }
    }

    void Updater::Start(App app, bool enabled, bool quiet)
    {
        m_app = std::move(app);
        m_enabled = enabled;
        m_quiet = quiet;
        m_version = OwnVersion();

        const std::wstring devFile = m_app.dataFolder + L"\\dev-update.txt";
        if (const UINT port = GetPrivateProfileIntW(L"Update", L"Port", 0, devFile.c_str()))
        {
            // L'unico indirizzo oltre a GitHub, e l'unico senza https: questo PC.
            m_dev.server = L"http://127.0.0.1:" + std::to_wstring(port) + L"/";
            m_dev.delayMs = GetPrivateProfileIntW(L"Update", L"DelayMs", 1000, devFile.c_str());
            m_dev.retryMs = GetPrivateProfileIntW(L"Update", L"RetryMs", 2000, devFile.c_str());
            Log(L"server di prova " + m_dev.server);
        }

        m_active = !m_dev.server.empty() || GetFileAttributesW((ExeFolder() + L"unins000.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
        if (!m_active)
        {
            return;
        }
        m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_show = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_prompt = CreateMutexW(nullptr, FALSE, kPromptMutex);
        m_thread = std::thread([this] { Run(); });
    }

    void Updater::Stop()
    {
        if (m_thread.joinable())
        {
            SetEvent(m_stop);
            m_transfer->Cancel();
            m_thread.join();
        }
        for (HANDLE* handle : { &m_stop, &m_wake, &m_show, &m_prompt })
        {
            if (*handle)
            {
                CloseHandle(*handle);
                *handle = nullptr;
            }
        }
    }

    void Updater::SetEnabled(bool enabled)
    {
        m_enabled = enabled;
        if (m_wake)
        {
            SetEvent(m_wake);
        }
    }

    std::wstring Updater::Available() const
    {
        std::scoped_lock lock(m_lock);
        return m_release.version;
    }

    void Updater::ShowPrompt()
    {
        if (m_show)
        {
            SetEvent(m_show);
        }
    }

    void Updater::Run()
    {
        const bool test = !m_dev.server.empty();
        if (WaitForSingleObject(m_stop, test ? m_dev.delayMs : m_quiet ? kQuietCheckMs : kFirstCheckMs) != WAIT_TIMEOUT)
        {
            return;
        }
        CleanDownloads();
        bool done = false; // si è saputo qual è l'ultima versione: fino al prossimo avvio basta così
        size_t attempt = 0;
        for (;;)
        {
            DWORD wait = INFINITE;
            if (!done && m_enabled)
            {
                const Check result = CheckNow();
                done = result != Check::Unreachable;
                if (result == Check::Newer && !m_quiet)
                {
                    Prompt();
                }
                else if (!done && attempt < ARRAYSIZE(kRetryMs))
                {
                    wait = test ? m_dev.retryMs : kRetryMs[attempt];
                    ++attempt;
                }
            }
            const HANDLE events[] = { m_stop, m_show, m_wake };
            switch (WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, wait))
            {
            case WAIT_OBJECT_0 + 1:
                ShowDialog(true);
                break;
            case WAIT_OBJECT_0 + 2:
                attempt = 0; // opzione riaccesa: si ricomincia
                break;
            case WAIT_TIMEOUT:
                break;
            default:
                return;
            }
        }
    }

    Updater::Check Updater::CheckNow()
    {
        const bool test = !m_dev.server.empty();
        const std::wstring url = test ? m_dev.server + L"update.txt" : L"https://github.com/" + m_app.repository + L"/releases/latest/download/update.txt";
        std::string text;
        DWORD error = 0;
        const auto result = m_transfer->Get(
            url, m_app.name + L"/" + m_version, kMaxTextBytes,
            [&text](const BYTE* data, DWORD size) {
                text.append(reinterpret_cast<const char*>(data), size);
                return true;
            },
            error);
        if (result == Transfer::Result::Missing)
        {
            Log(L"l'ultima release non ha update.txt.");
            return Check::Missing;
        }
        if (result != Transfer::Result::Done)
        {
            if (result != Transfer::Result::Cancelled)
            {
                Log(L"controllo non riuscito (" + std::to_wstring(error) + L").");
            }
            return Check::Unreachable;
        }
        const wchar_t* why = L"";
        auto release = ReadUpdateFile(text, m_app, test, why);
        if (!release)
        {
            Log(std::wstring(L"risposta scartata: ") + why + L".");
            return Check::Unreachable;
        }
        const bool newer = IsNewer(release->version, m_version);
        Log(L"ultima versione " + release->version + L", in uso " + m_version + (newer ? L": da proporre." : L"."));
        if (!newer)
        {
            return Check::Current;
        }
        std::scoped_lock lock(m_lock);
        m_release = std::move(*release);
        return Check::Newer;
    }

    void Updater::Prompt()
    {
        bool mine = false;  // il mutex fra le due app
        bool asked = false; // chiesta dal menu: subito
        while (!asked)
        {
            QUERY_USER_NOTIFICATION_STATE state{};
            const bool busy = SUCCEEDED(SHQueryUserNotificationState(&state)) &&
                              (state == QUNS_NOT_PRESENT || state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE);
            if (mine && !busy)
            {
                break;
            }
            const HANDLE events[] = { m_stop, m_show, m_wake, m_prompt };
            const DWORD event = WaitForMultipleObjects(mine ? 3 : 4, events, FALSE, mine ? kBusyMs : INFINITE);
            if (event == WAIT_OBJECT_0 + 1)
            {
                asked = true;
            }
            else if (event == WAIT_OBJECT_0 + 3 || event == WAIT_ABANDONED_0 + 3)
            {
                mine = true;
            }
            else if (event != WAIT_TIMEOUT && !(event == WAIT_OBJECT_0 + 2 && m_enabled))
            {
                // La tray si chiude, o l'opzione è stata spenta: resta la voce nel menu.
                if (mine)
                {
                    ReleaseMutex(m_prompt);
                }
                return;
            }
        }
        ShowDialog(asked);
        if (mine)
        {
            ReleaseMutex(m_prompt); // ora può comparire quella dell'altra app
        }
    }

    void Updater::ShowDialog(bool activate)
    {
        Release release;
        {
            std::scoped_lock lock(m_lock);
            release = m_release;
        }
        if (release.version.empty())
        {
            return;
        }
        Log(L"finestra per la versione " + release.version + (activate ? L" (dal menu)." : L"."));
        UpdateDialog dialog(
            m_app, release, m_version, L"https://github.com/" + m_app.repository + L"/releases/tag/v" + release.version,
            [&](std::function<void(ULONGLONG)> const& progress, std::function<bool()> const& installing) { return Install(release, progress, installing); },
            [this] { m_transfer->Cancel(); });
        // Un thread suo: chiusa la finestra non ne restano di nascoste su questo, che poi aspetta senza leggere messaggi.
        std::thread([&] { dialog.Show(activate, m_stop, m_show); }).join();
        if (WaitForSingleObject(m_stop, 0) != WAIT_OBJECT_0)
        {
            Log(L"finestra chiusa: si richiede al prossimo avvio.");
        }
    }

    std::wstring Updater::DownloadFolder() const
    {
        return m_app.dataFolder + L"\\update";
    }

    void Updater::CleanDownloads() const
    {
        const std::wstring folder = DownloadFolder();
        WIN32_FIND_DATAW find{};
        const HANDLE search = FindFirstFileW((folder + L"\\" + m_app.name + L"-*").c_str(), &find);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                DeleteFileW((folder + L"\\" + find.cFileName).c_str()); // (se l'installer sta ancora finendo resta fino al prossimo avvio)
            } while (FindNextFileW(search, &find));
            FindClose(search);
        }
        RemoveDirectoryW(folder.c_str()); // (solo se è vuota)
    }

    std::wstring Updater::Install(Release const& release, std::function<void(ULONGLONG)> const& progress, std::function<bool()> const& installing)
    {
        const auto fail = [this](const wchar_t* logged, std::wstring const& shown, DWORD code) {
            Log(std::wstring(logged) + L" (" + std::to_wstring(code) + L").");
            return shown + m_app.Tr(L" (error ", L" (errore ") + std::to_wstring(code) + L")";
        };
        const auto cancelled = [this] {
            Log(L"scaricamento annullato.");
            return std::wstring{};
        };
        m_transfer->Reset();
        if (WaitForSingleObject(m_stop, 0) == WAIT_OBJECT_0)
        {
            return {}; // la tray si sta chiudendo (il suo Cancel può essere arrivato prima di Reset)
        }
        CreateDirectoryW(DownloadFolder().c_str(), nullptr);
        const std::wstring path = DownloadFolder() + L"\\" + release.file;
        const wchar_t* const notSaved = m_app.Tr(L"The downloaded file can't be saved.", L"Il file scaricato non si può salvare.");
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return fail(L"file da scaricare non creato", notSaved, GetLastError());
        }
        const std::wstring url = m_dev.server.empty()
                                     ? L"https://github.com/" + m_app.repository + L"/releases/download/v" + release.version + L"/" + release.file
                                     : m_dev.server + release.file;
        ULONGLONG received = 0;
        bool saved = true;
        DWORD error = 0;
        const auto result = m_transfer->Get(
            url, m_app.name + L"/" + m_version, release.size,
            [&](const BYTE* data, DWORD size) {
                DWORD written = 0;
                saved = WriteFile(file, data, size, &written, nullptr) && written == size;
                received += size;
                progress(received);
                return saved;
            },
            error);
        CloseHandle(file);
        if (result == Transfer::Result::Cancelled)
        {
            DeleteFileW(path.c_str());
            return cancelled();
        }
        if (!saved)
        {
            DeleteFileW(path.c_str());
            return fail(L"file da scaricare non scritto", notSaved, error);
        }
        // Un file più corto è una connessione caduta; uno più lungo, o diverso, lo scarta il controllo qui sotto.
        if (error != ERROR_FILE_TOO_LARGE && (result != Transfer::Result::Done || received < release.size))
        {
            DeleteFileW(path.c_str());
            return fail(L"scaricamento non riuscito",
                        m_app.Tr(L"The download stopped. Check your network and try again.", L"Lo scaricamento si è interrotto. Controlla la rete e riprova."),
                        error ? error : ERROR_HANDLE_EOF);
        }

        // Da qui il file resta aperto senza permettere ad altri di cambiarlo: quello controllato è quello che si esegue.
        const ULONGLONG downloaded = GetTickCount64();
        do
        {
            file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            error = GetLastError();
        } while (file == INVALID_HANDLE_VALUE && error == ERROR_SHARING_VIOLATION && GetTickCount64() - downloaded < kOpenMs && !m_transfer->Cancelled(200));
        const std::string sha256 = file != INVALID_HANDLE_VALUE ? HashOf(file, error) : std::string{};
        const auto discard = [&] {
            if (file != INVALID_HANDLE_VALUE)
            {
                CloseHandle(file);
            }
            DeleteFileW(path.c_str());
        };
        if (m_transfer->Cancelled())
        {
            discard();
            return cancelled();
        }
        if (sha256.empty())
        {
            discard();
            return fail(L"file scaricato non leggibile",
                        m_app.Tr(L"The downloaded file can't be opened. Your antivirus may be checking it: try again in a minute.",
                                 L"Il file scaricato non si può aprire. Forse l'antivirus lo sta controllando: riprova fra un minuto."),
                        error);
        }
        if (sha256 != release.sha256)
        {
            discard();
            Log(L"il file scaricato non è quello firmato: non si esegue.");
            return m_app.Tr(L"The downloaded file isn't the published one, so it wasn't installed.",
                            L"Il file scaricato non è quello pubblicato: non è stato installato.");
        }
        if (!installing()) // (prima di avviarlo: mentre l'antivirus lo controlla l'avvio può durare parecchi secondi)
        {
            discard();
            return cancelled();
        }

        CreateDirectoryW((m_app.dataFolder + L"\\logs").c_str(), nullptr);
        // /DIR: si aggiorna questa copia, anche se la sua cartella è stata spostata dopo averla installata.
        std::wstring command = L"\"" + path + L"\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /UPDATE=1 /DIR=\"" + ExeFolder() + L"\" /LOG=\"" +
                               m_app.dataFolder + L"\\logs\\update.log\"";
        STARTUPINFOW startup{ sizeof(startup) };
        PROCESS_INFORMATION process{};
        const BOOL started = CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, m_app.dataFolder.c_str(), &startup, &process);
        const DWORD startError = started ? 0 : GetLastError();
        CloseHandle(file);
        if (!started)
        {
            return fail(L"installer non avviato", m_app.Tr(L"Windows didn't start the installer.", L"Windows non ha avviato l'installazione."), startError);
        }
        CloseHandle(process.hThread);
        Log(L"installazione della versione " + release.version + L" avviata.");
        // L'installer chiude questa tray (--exit): m_stop. Se finisce prima lui, qualcosa è andato storto.
        const HANDLE events[] = { m_stop, process.hProcess };
        const DWORD event = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        if (event == WAIT_OBJECT_0 || code == 0)
        {
            return {};
        }
        return fail(L"installazione non riuscita",
                    m_app.Tr(L"The installation stopped. You still have version ", L"L'installazione si è fermata. Resta la versione ") + m_version + L".", code);
    }
}
