#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <algorithm>

#pragma comment(lib, "ws2_32.lib")

// --- Глобальные переменные ---
HWND hChat, hInput, hIp, hStatus, hStickerWnd = NULL;
SOCKET srvSock = INVALID_SOCKET, mySock = INVALID_SOCKET;
std::vector<SOCKET> clients;
std::mutex mtxClients, mtxUI;
HFONT hFont, hStickerFont;

const wchar_t* stickers[] = { L"\U0001F602", L"\u2764\uFE0F", L"\U0001F525", L"\U0001F44D", L"\U0001F389", L"\U0001F60E", L"\U0001F62D", L"\U0001F47B" };

// Макрос для быстрого создания элементов интерфейса
#define ADD_CTRL(cls, txt, style, x, y, w, h, id) \
    CreateWindowW(cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd, (HMENU)(INT_PTR)id, NULL, NULL);

// --- Конвертация строк UTF-8 <-> Unicode ---
std::wstring ToWStr(const std::string& str) {
    if (str.empty()) return L"";
    std::wstring wstr(str.length(), 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.length(), &wstr[0], (int)wstr.length());
    return wstr;
}
std::string ToStr(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    std::string str(wstr.length() * 2, 0);
    int len = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.length(), &str[0], (int)str.length(), NULL, NULL);
    str.resize(len);
    return str;
}

// --- Работа с интерфейсом ---
void AddMsg(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(mtxUI);
    int len = GetWindowTextLength(hChat);
    SendMessage(hChat, EM_SETSEL, len, len);
    SendMessage(hChat, EM_REPLACESEL, FALSE, (LPARAM)((len > 0 ? L"\r\n" : L"") + text).c_str());
    SendMessage(hChat, EM_SCROLLCARET, 0, 0);
}

void AddSticker(const std::wstring& text) {
    int len = GetWindowTextLengthW(hInput);
    SendMessageW(hInput, EM_SETSEL, len, len);
    SendMessageW(hInput, EM_REPLACESEL, TRUE, (LPARAM)text.c_str());
    SetFocus(hInput);
}

// --- Сеть ---
void Broadcast(const std::string& msg, SOCKET sender) {
    std::lock_guard<std::mutex> lock(mtxClients);
    for (SOCKET c : clients) if (c != sender) send(c, msg.c_str(), (int)msg.length(), 0);
}

void ReceiveThread(SOCKET sock) {
    char buf[4096];
    while (true) {
        int bytes = recv(sock, buf, sizeof(buf) - 1, 0);
        if (bytes <= 0) {
            std::lock_guard<std::mutex> lock(mtxClients);
            clients.erase(std::remove(clients.begin(), clients.end(), sock), clients.end());
            closesocket(sock);
            AddMsg(L"[СИСТЕМА] Собеседник отключился.");
            break;
        }
        buf[bytes] = '\0';
        std::string msg(buf);
        AddMsg(ToWStr(msg));
        if (srvSock != INVALID_SOCKET) Broadcast(msg, sock); // Сервер пересылает всем
    }
}

void AcceptThread(SOCKET server) {
    while (true) {
        SOCKET client = accept(server, NULL, NULL);
        if (client == INVALID_SOCKET) break;
        {
            std::lock_guard<std::mutex> lock(mtxClients);
            clients.push_back(client);
        }
        AddMsg(L"[СИСТЕМА] Новый пользователь подключился!");
        std::thread(ReceiveThread, client).detach();
    }
}

// --- Окна ---
LRESULT CALLBACK StickerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        for (int i = 0; i < 8; i++) {
            HWND btn = CreateWindowW(L"Button", stickers[i], WS_CHILD | WS_VISIBLE, (i % 4) * 70 + 10, (i / 4) * 70 + 10, 60, 60, hwnd, (HMENU)(INT_PTR)(100 + i), NULL, NULL);
            SendMessage(btn, WM_SETFONT, (WPARAM)hStickerFont, TRUE);
        }
    }
    else if (msg == WM_COMMAND && LOWORD(wParam) >= 100 && LOWORD(wParam) < 108) {
        AddSticker(stickers[LOWORD(wParam) - 100]);
        ShowWindow(hwnd, SW_HIDE);
    }
    else if (msg == WM_CLOSE) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        hFont = CreateFontW(18, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
        hStickerFont = CreateFontW(36, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI Emoji");

        ADD_CTRL(L"Static", L"IP:", 0, 10, 15, 25, 20, 0);
        hIp = ADD_CTRL(L"Edit", L"127.0.0.1", WS_BORDER, 35, 12, 100, 28, 0);
        ADD_CTRL(L"Button", L"Создать чат (Сервер)", BS_PUSHBUTTON, 145, 10, 145, 32, 1);
        ADD_CTRL(L"Button", L"Подключиться (Клиент)", BS_PUSHBUTTON, 295, 10, 145, 32, 2);
        ADD_CTRL(L"Button", L"Помощь", BS_PUSHBUTTON, 445, 10, 125, 32, 5);
        hStatus = ADD_CTRL(L"Static", L"Статус: Не подключено", 0, 10, 50, 500, 20, 0);

        hChat = ADD_CTRL(L"Edit", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY, 10, 75, 560, 280, 0);
        hInput = ADD_CTRL(L"Edit", L"", WS_BORDER | ES_AUTOHSCROLL, 10, 370, 290, 32, 0);
        ADD_CTRL(L"Button", L"Стикеры", BS_PUSHBUTTON, 305, 370, 90, 32, 6);
        ADD_CTRL(L"Button", L"Отправить", BS_PUSHBUTTON, 400, 370, 170, 32, 3);

        EnumChildWindows(hwnd, [](HWND child, LPARAM p) -> BOOL { SendMessage(child, WM_SETFONT, p, TRUE); return TRUE; }, (LPARAM)hFont);

        WNDCLASSW swc = {};
        swc.lpfnWndProc = StickerProc; swc.hInstance = GetModuleHandle(NULL);
        swc.lpszClassName = L"Sticker"; swc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassW(&swc);
    }
    else if (msg == WM_COMMAND) {
        int id = LOWORD(wParam);
        if (id == 1) { // СЕРВЕР
            srvSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            int opt = 1; setsockopt(srvSock, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));
            sockaddr_in addr = { AF_INET, htons(8888), INADDR_ANY };
            if (bind(srvSock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) { MessageBoxW(hwnd, L"Порт занят!", L"Ошибка", MB_ICONERROR); return 0; }
            listen(srvSock, SOMAXCONN);
            SetWindowTextW(hStatus, L"Статус: Ожидание подключений (Сервер)");
            AddMsg(L"[СИСТЕМА] Чат создан. Ждем подключений...");
            std::thread(AcceptThread, srvSock).detach();
        }
        else if (id == 2) { // КЛИЕНТ
            mySock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in addr = { AF_INET, htons(8888) };
            inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
            if (connect(mySock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) { MessageBoxW(hwnd, L"Сервер не запущен!", L"Ошибка", MB_ICONERROR); return 0; }
            SetWindowTextW(hStatus, L"Статус: Подключено (Клиент)");
            AddMsg(L"[СИСТЕМА] Вы в чате!");
            std::thread(ReceiveThread, mySock).detach();
        }
        else if (id == 3) { // ОТПРАВИТЬ
            wchar_t buf[1024]; GetWindowTextW(hInput, buf, 1024);
            if (wcslen(buf) == 0) return 0;
            std::string utf8 = ToStr(buf);
            if (srvSock != INVALID_SOCKET) { AddMsg(L"Сервер: " + std::wstring(buf)); Broadcast("[Сервер]: " + utf8, INVALID_SOCKET); }
            else if (mySock != INVALID_SOCKET) { AddMsg(L"Вы: " + std::wstring(buf)); send(mySock, ("[Клиент]: " + utf8).c_str(), (int)("[Клиент]: " + utf8).length(), 0); }
            else MessageBoxW(hwnd, L"Подключитесь к чату!", L"Внимание", MB_ICONWARNING);
            SetWindowTextW(hInput, L"");
        }
        else if (id == 5) { // ПОМОЩЬ
            MessageBoxW(hwnd, L"1. Один нажимает «Создать чат».\n2. Остальные нажимают «Подключиться».\n3. Пишите текст и жмите «Отправить».\n4. Стикеры добавляют эмодзи.", L"Помощь", MB_ICONINFORMATION);
        }
        else if (id == 6) { // СТИКЕРЫ
            if (!hStickerWnd) hStickerWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"Sticker", L"Стикеры", WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 310, 160, hwnd, NULL, NULL, NULL);
            ShowWindow(hStickerWnd, SW_SHOW); SetForegroundWindow(hStickerWnd);
        }
    }
    else if (msg == WM_DESTROY) {
        if (srvSock != INVALID_SOCKET) closesocket(srvSock);
        if (mySock != INVALID_SOCKET) closesocket(mySock);
        PostQuitMessage(0);
    }
    else return DefWindowProcW(hwnd, msg, wParam, lParam);
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = MainProc; wc.hInstance = hInst;
    wc.lpszClassName = L"MainClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowW(L"MainClass", L"Мессенджер", WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_THICKFRAME, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, NULL, NULL, hInst, NULL);
    ShowWindow(hwnd, nCmdShow); UpdateWindow(hwnd);

    MSG msg; while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    WSACleanup(); return 0;
}
