// Controllo e installazione degli aggiornamenti (versione Windows).
#pragma once
#include <winhttp.h>
#include <bcrypt.h>
#ifndef FO_BUILD
#define FO_BUILD 0
#endif
#ifndef FO_BASE
#define FO_BASE L"https://github.com/sajikur/FiringOrder/releases/latest/download/"
#endif
#define FO_STR2(x) #x
#define FO_STR(x) FO_STR2(x)
#define FO_VERSIONE "1.2." FO_STR(FO_BUILD)
struct Aggiornatore {
    enum { Nulla, Controllo, Aggiornata, Disponibile, Scarico, Pronta, Errore };
    std::atomic<int> stato{Nulla}, perc{0}; std::mutex mx; std::wstring versione, errore; std::string file, sha; std::atomic<bool> occupato{false};
    static std::wstring me() { wchar_t b[MAX_PATH * 2]; GetModuleFileNameW(nullptr, b, MAX_PATH * 2); return b; }
    static bool scarica(const std::wstring& url, std::vector<unsigned char>& out, size_t massimo, std::atomic<int>* p) {
        URL_COMPONENTS u{}; u.dwStructSize = sizeof u; wchar_t host[256], path[2048]; u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 2048; if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
        bool ok = false; HINTERNET s = WinHttpOpen(L"FiringOrder", 4 /* proxy automatico */, nullptr, nullptr, 0); if (!s) s = WinHttpOpen(L"FiringOrder", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0); if (!s) return false;
        WinHttpSetTimeouts(s, 8000, 8000, 15000, 20000); HINTERNET c = WinHttpConnect(s, host, u.nPort, 0), r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, (u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_REFRESH) : nullptr;
        if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD code = 0, z = sizeof code, len = 0; WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &z, nullptr); z = sizeof len; WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &len, &z, nullptr);
            if (code == 200) { ok = true; out.clear(); std::vector<unsigned char> b(65536); DWORD n; for (;;) { if (!WinHttpReadData(r, b.data(), (DWORD)b.size(), &n)) { ok = false; break; } if (!n) break; out.insert(out.end(), b.begin(), b.begin() + n); if (out.size() > massimo) { ok = false; break; } if (p && len) *p = (int)(out.size() * 100 / len); } if (len && out.size() != len) ok = false; }
        }
        if (r) WinHttpCloseHandle(r);
        if (c) WinHttpCloseHandle(c);
        WinHttpCloseHandle(s); return ok;
    }
    static std::string sha256(const std::vector<unsigned char>& d) {
        BCRYPT_ALG_HANDLE a; BCRYPT_HASH_HANDLE h = nullptr; unsigned char o[32]{}; if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) return "";
        const bool ok = !BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) && !BCryptHashData(h, (PUCHAR)d.data(), (ULONG)d.size(), 0) && !BCryptFinishHash(h, o, 32, 0); if (h) BCryptDestroyHash(h); BCryptCloseAlgorithmProvider(a, 0);
        std::string s; char b[3]; for (unsigned char c : o) { snprintf(b, 3, "%02x", c); s += b; } return ok ? s : "";
    }
    static std::string campo(const std::string& j, const std::string& k, size_t da = 0) {
        size_t i = j.find("\"" + k + "\"", da); if (i == std::string::npos) return ""; i = j.find(':', i); if (i == std::string::npos) return ""; ++i; while (i < j.size() && j[i] == ' ') ++i;
        if (i < j.size() && j[i] == '"') { const size_t e = j.find('"', i + 1); return e == std::string::npos ? "" : j.substr(i + 1, e - i - 1); }
        size_t e = i; while (e < j.size() && isdigit((unsigned char)j[e])) ++e; return j.substr(i, e - i);
    }
    void err(const wchar_t* s) { { std::lock_guard<std::mutex> l(mx); errore = s; } stato = Errore; }
    void controlla() {
        if (occupato.exchange(true)) return; stato = Controllo;
        std::thread([this] {
            std::vector<unsigned char> d; if (!scarica(std::wstring(FO_BASE) + L"versione.json", d, 1 << 20, nullptr)) err(L"Controllo non riuscito: verifica la connessione");
            else { const std::string j(d.begin(), d.end()); const int b = atoi(campo(j, "build").c_str()); const size_t e = j.find("\"exe\""); if (!b || e == std::string::npos) err(L"Risposta non valida dal server");
                else { { std::lock_guard<std::mutex> l(mx); const std::string v = campo(j, "versione"); versione.assign(v.begin(), v.end()); file = campo(j, "file", e); sha = campo(j, "sha256", e); } stato = b > FO_BUILD ? Disponibile : Aggiornata; } }
            occupato = false;
        }).detach();
    }
    void installa() {
        if (stato != Disponibile || occupato.exchange(true)) return; perc = 0; stato = Scarico;
        std::thread([this] {
            std::vector<unsigned char> d; std::string f, h; { std::lock_guard<std::mutex> l(mx); f = file; h = sha; } const std::wstring io = me(), nuovo = io + L".nuovo", vecchio = io + L".vecchio";
            if (!scarica(std::wstring(FO_BASE) + std::wstring(f.begin(), f.end()), d, 200u << 20, &perc)) err(L"Scaricamento interrotto: riprova");
            else if (h.size() != 64 || sha256(d) != h || d.size() < 1000 || d[0] != 'M' || d[1] != 'Z') err(L"File non integro: non ho cambiato nulla");
            else {
                FILE* o = _wfopen(nuovo.c_str(), L"wb"); bool ok = o && fwrite(d.data(), 1, d.size(), o) == d.size(); if (o) ok = !fclose(o) && ok;
                if (!ok) { DeleteFileW(nuovo.c_str()); err(L"Cartella protetta: sposta il programma in Documenti"); }
                else { DeleteFileW(vecchio.c_str()); if (!MoveFileW(io.c_str(), vecchio.c_str())) { DeleteFileW(nuovo.c_str()); err(L"Non riesco a sostituire il programma"); } else if (!MoveFileW(nuovo.c_str(), io.c_str())) { MoveFileW(vecchio.c_str(), io.c_str()); err(L"Non riesco a sostituire il programma"); } else stato = Pronta; }
            }
            occupato = false;
        }).detach();
    }
    static bool riavvia() { STARTUPINFOW s{}; s.cb = sizeof s; PROCESS_INFORMATION p{}; std::wstring c = L"\"" + me() + L"\" --dopo-aggiornamento"; if (!CreateProcessW(nullptr, &c[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p)) return false; CloseHandle(p.hThread); CloseHandle(p.hProcess); return true; }
    static void pulisci() { std::thread([] { const std::wstring v = me() + L".vecchio"; for (int i = 0; i < 20 && GetFileAttributesW(v.c_str()) != INVALID_FILE_ATTRIBUTES && !DeleteFileW(v.c_str()); ++i) Sleep(500); }).detach(); }
};
