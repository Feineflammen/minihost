#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <initguid.h>
#include "audio.hpp"

namespace app {
using std::to_wstring;
using std::vector;
using std::wstring;
using namespace mini;
HINSTANCE instance;
HWND mainWnd, editor, pluginBox, midiBox, outputBox, sizeBox, gainBar, openEditor, play, panic, retry;
HFONT body, small, title, button;
HBRUSH canvas;
int dpi = 96;
int px(int n) { return MulDiv(n, dpi, 96); }
constexpr int width = 584, height = 384;
constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
constexpr COLORREF paper = RGB(245, 247, 249), navy = RGB(20, 32, 49), muted = RGB(77, 94, 112),
                   mint = RGB(93, 232, 193), teal = RGB(0, 104, 89), red = RGB(171, 45, 43);
enum { Plugin = 100, Browse, Midi, Output, Size, Gain, ShowEditor, Test, Panic, Retry, Refresh };
constexpr UINT autoStart = WM_APP + 10;
const int sizes[] = {0, 32, 64, 128, 256, 512, 1024, 2048};
auto engineStorage = std::make_unique<Engine>();
Engine &synth = *engineStorage;
sound::Audio audio(synth);
HMODULE dll = nullptr;
IPluginFactory *factory = nullptr;
bool entered = false, loaded = false, busy = false, viewAttached = false;
IPlugView *view = nullptr;
HMIDIIN midi = nullptr;
std::atomic<bool> midiActivity{false};
vector<sound::Device> outputs;
vector<wstring> plugins;
vector<UINT> midiIds;
wstring root, ini, path, stateFile, status, midiWarning;
bool isError = false;
int volume = 50;
float meter = 0;
int midiFlash = 0;
void redraw(int y, int bottom) {
    RECT r{0, px(y), px(width), px(bottom)};
    InvalidateRect(mainWnd, &r, FALSE);
}
void report(wstring msg, bool err = false) {
    status = msg;
    isError = err;
    redraw(337, height);
    redraw(0, 64);
}
wstring get(const wchar_t *key) {
    wchar_t buf[4096]{};
    GetPrivateProfileStringW(L"Player", key, L"", buf, 4096, ini.c_str());
    return buf;
}
void save(const wchar_t *key, const wstring &value) {
    WritePrivateProfileStringW(L"Player", key, value.c_str(), ini.c_str());
}
wstring base(const wstring &p) { return p.substr(p.find_last_of(L"\\/") + 1); }
bool isVst(const wstring &p) { return p.size() > 5 && !_wcsicmp(p.c_str() + p.size() - 5, L".vst3"); }
bool exists(const wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
void add(HWND h, const wstring &s) { SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)s.c_str()); }
int sel(HWND h) { return (int)SendMessageW(h, CB_GETCURSEL, 0, 0); }
void select(HWND h, int i) { SendMessageW(h, CB_SETCURSEL, i, 0); }
wstring selected(HWND h) {
    int i = sel(h);
    if (i < 0)
        return {};
    int n = (int)SendMessageW(h, CB_GETLBTEXTLEN, i, 0);
    vector<wchar_t> b(n + 2);
    SendMessageW(h, CB_GETLBTEXT, i, (LPARAM)b.data());
    return b.data();
}
void CALLBACK receive(HMIDIIN, UINT kind, DWORD_PTR, DWORD_PTR data, DWORD_PTR) {
    if ((kind == MIM_DATA || kind == MIM_MOREDATA) && (data & 0xf0) != 0xf0) {
        midiActivity.store(true);
        if (!synth.host.midi.push((unsigned)data))
            synth.host.panic = true;
    }
}
void closeMidi() {
    if (midi) {
        midiInStop(midi);
        midiInReset(midi);
        midiInClose(midi);
        midi = nullptr;
    }
}
void startMidi() {
    closeMidi();
    midiWarning.clear();
    int i = sel(midiBox);
    if (i <= 0 || i > int(midiIds.size()) || !audio.running)
        return;
    if (midiInOpen(&midi, midiIds[i - 1], (DWORD_PTR)receive, 0, CALLBACK_FUNCTION) != MMSYSERR_NOERROR ||
        midiInStart(midi) != MMSYSERR_NOERROR) {
        closeMidi();
        midiWarning = L"MIDI-Gerät belegt oder nicht erreichbar.";
    }
}
void showStatus() {
    if (!midiWarning.empty()) {
        report(midiWarning, true);
        return;
    }
    if (!audio.running)
        return;
    int period = audio.asio.p ? audio.frames : (audio.period ? audio.period : audio.frames);
    wstring msg = to_wstring((int)audio.rate) + L" Hz   ·   " + to_wstring(period) + L" Samples";
    if (!audio.asio.p && period != audio.frames)
        msg += L"   ·   VST-Block bis " + to_wstring(audio.frames);
    if (!midi)
        msg += L"   ·   MIDI aus";
    report(msg);
}
void enable() {
    EnableWindow(openEditor, loaded && synth.ctrl);
    EnableWindow(play, audio.running);
    EnableWindow(panic, audio.running);
    EnableWindow(retry, loaded);
}
void start() {
    if (!loaded)
        return;
    const bool wasBusy = busy;
    busy = true;
    closeMidi();
    KillTimer(mainWnd, 2);
    int d = std::max(0, sel(outputBox)), s = std::max(0, sel(sizeBox));
    auto error = audio.start(mainWnd, outputs.at(d), sizes[s]);
    if (error)
        report(error, true);
    else {
        startMidi();
        showStatus();
    }
    enable();
    busy = wasBusy;
}
void scanDevices() {
    closeMidi();
    outputs = sound::devices();
    SendMessageW(outputBox, CB_RESETCONTENT, 0, 0);
    int index = 0;
    wstring last = get(L"Output");
    for (size_t i = 0; i < outputs.size(); i++) {
        add(outputBox, outputs[i].title);
        if (outputs[i].id == last)
            index = (int)i;
    }
    select(outputBox, index);
    SendMessageW(midiBox, CB_RESETCONTENT, 0, 0);
    midiIds.clear();
    add(midiBox, L"Kein MIDI-Eingang");
    last = get(L"MIDI");
    index = 0;
    for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
        MIDIINCAPSW cap{};
        if (midiInGetDevCapsW(i, &cap, sizeof cap))
            continue;
        add(midiBox, cap.szPname);
        midiIds.push_back(i);
        if (last == cap.szPname || (last.empty() && !index))
            index = (int)midiIds.size();
    }
    select(midiBox, index);
}
tresult resizeEditor(IPlugView *v, ViewRect *r) {
    if (!editor || v != view || !r || r->getWidth() < 1 || r->getHeight() < 1 || r->getWidth() > 16384 ||
        r->getHeight() > 16384)
        return kResultFalse;
    RECT rect{0, 0, r->getWidth(), r->getHeight()};
    AdjustWindowRectEx(&rect, style, FALSE, 0);
    SetWindowPos(editor, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return v->onSize(r);
}
void removeView() {
    if (view) {
        if (viewAttached)
            view->removed();
        viewAttached = false;
        view->setFrame(nullptr);
        drop(view);
    }
    if (editor) {
        DestroyWindow(editor);
        editor = nullptr;
    }
}
void showView(bool manual) {
    if (!loaded || !synth.ctrl)
        return;
    if (!view) {
        view = synth.ctrl->createView(ViewType::kEditor);
        if (!view) {
            if (manual)
                report(L"Dieses Instrument bietet keinen eigenen Editor.", true);
            return;
        }
        editor = CreateWindowExW(0, L"MiniHostEditor", base(path).c_str(), style | WS_CLIPCHILDREN,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 600, 400, nullptr, nullptr, instance, nullptr);
        if (editor) {
            synth.host.resize = resizeEditor;
            view->setFrame(&synth.host);
            ViewRect r{0, 0, 600, 400};
            view->getSize(&r);
            RECT rect{0, 0, std::clamp(r.getWidth(), 1, 16384), std::clamp(r.getHeight(), 1, 16384)};
            AdjustWindowRectEx(&rect, style, FALSE, 0);
            SetWindowPos(editor, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            viewAttached = view->attached(editor, kPlatformTypeHWND) == kResultOk;
            if (viewAttached && view->getSize(&r) == kResultOk)
                resizeEditor(view, &r);
        }
        if (!viewAttached) {
            removeView();
            report(L"Plugin-Editor konnte nicht geöffnet werden.", true);
            return;
        }
    }
    ShowWindow(editor, SW_RESTORE);
    SetForegroundWindow(editor);
}
void unload() {
    closeMidi();
    KillTimer(mainWnd, 2);
    audio.stop();
    removeView();
    if (loaded) {
        auto temp = stateFile + L"." + to_wstring(GetCurrentProcessId()) + L".tmp";
        if (auto f = _wfopen(temp.c_str(), L"wb")) {
            bool ok = synth.save(f);
            if (fclose(f) != 0)
                ok = false;
            if (!ok || !MoveFileExW(temp.c_str(), stateFile.c_str(),
                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                DeleteFileW(temp.c_str());
        }
    }
    synth.close();
    loaded = false;
    meter = 0;
    midiFlash = 0;
    drop(factory);
    if (dll) {
        auto fn = (bool (*)())GetProcAddress(dll, "ExitDll");
        if (entered && fn)
            fn();
        FreeLibrary(dll);
        dll = nullptr;
        entered = false;
    }
    enable();
}
const wchar_t *load() {
    wstring binary = path;
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        return L"Instrument nicht gefunden.";
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        binary += L"\\Contents\\x86_64-win\\" + base(path);
        if (!exists(binary))
            return L"Im VST3-Ordner fehlt das x64-Modul. Originalnamen beibehalten.";
    }
    dll = LoadLibraryExW(binary.c_str(), nullptr,
                         LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!dll)
        return GetLastError() == ERROR_BAD_EXE_FORMAT
                   ? L"Es wird ein Windows-x64-Plugin benötigt."
                   : L"Plugin oder eine benötigte DLL fehlt. Installation prüfen.";
    auto entry = (bool (*)())GetProcAddress(dll, "InitDll");
    if (entry && !entry())
        return L"Das Plugin konnte nicht initialisiert werden.";
    entered = true;
    auto create = (IPluginFactory * (*)()) GetProcAddress(dll, "GetPluginFactory");
    if (!create || !(factory = create()))
        return L"Keine gültige VST3-Factory.";
    if (auto error = synth.open(factory))
        return error;
    stateFile = root + L"MiniHost-";
    for (unsigned char b : synth.info.cid) {
        wchar_t hex[4];
        swprintf(hex, 4, L"%02X", b);
        stateFile += hex;
    }
    stateFile += L".state";
    auto file = _wfopen(stateFile.c_str(), L"rb");
    synth.restore(file);
    if (file)
        fclose(file);
    loaded = true;
    return nullptr;
}
void choose(const wstring &p) {
    if (busy || !isVst(p))
        return;
    busy = true;
    unload();
    path = p;
    report(L"Instrument wird geladen …");
    UpdateWindow(mainWnd);
    auto it = std::find(plugins.begin(), plugins.end(), p);
    if (it == plugins.end()) {
        plugins.push_back(p);
        add(pluginBox, base(p));
        select(pluginBox, (int)plugins.size());
    } else
        select(pluginBox, (int)(it - plugins.begin()) + 1);
    if (auto err = load()) {
        unload();
        report(err, true);
    } else {
        save(L"Instrument", path);
        start();
        showView(false);
    }
    busy = false;
}
void scan(bool startup) {
    plugins.clear();
    SendMessageW(pluginBox, CB_RESETCONTENT, 0, 0);
    add(pluginBox, L"Instrument wählen …");
    WIN32_FIND_DATAW f{};
    HANDLE search = FindFirstFileW((root + L"*.vst3").c_str(), &f);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (isVst(f.cFileName))
                plugins.push_back(root + f.cFileName);
        } while (FindNextFileW(search, &f));
        FindClose(search);
    }
    std::sort(plugins.begin(), plugins.end());
    for (auto &p : plugins)
        add(pluginBox, base(p));
    select(pluginBox, 0);
    if (!startup && loaded) {
        auto it = std::find(plugins.begin(), plugins.end(), path);
        if (it == plugins.end()) {
            plugins.push_back(path);
            add(pluginBox, base(path));
            select(pluginBox, (int)plugins.size());
        } else
            select(pluginBox, (int)(it - plugins.begin()) + 1);
        return;
    }
    if (startup && (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
        report(L"Automatisches Laden übersprungen. Instrument auswählen.");
        return;
    }
    wstring last = get(L"Instrument");
    if (plugins.size() == 1)
        choose(plugins.front());
    else if (isVst(last) && exists(last) &&
             (plugins.empty() || std::find(plugins.begin(), plugins.end(), last) != plugins.end()))
        choose(last);
    else
        report(plugins.empty() ? L"Eine .vst3 hierher ziehen oder über „Öffnen“ auswählen."
                               : L"Mehrere Instrumente gefunden. Bitte eines auswählen.");
}
void browse() {
    wchar_t file[4096]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = mainWnd;
    dialog.lpstrFilter = L"VST3-Instrument (*.vst3)\0*.vst3\0\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = 4096;
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST;
    if (GetOpenFileNameW(&dialog))
        choose(file);
}
HWND control(const wchar_t *type, const wchar_t *text, DWORD flags, int id, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | flags, px(x), px(y), px(w),
                             px(h), mainWnd, (HMENU)(INT_PTR)id, instance, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)body, TRUE);
    return c;
}
HWND combo(int id, int x, int y, int w) {
    auto h =
        control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | CBS_NOINTEGRALHEIGHT, id, x, y, w, 300);
    SendMessageW(h, CB_SETITEMHEIGHT, (WPARAM)-1, px(25));
    SendMessageW(h, CB_SETITEMHEIGHT, 0, px(25));
    SendMessageW(h, CB_SETDROPPEDWIDTH, px(std::max(160, w)), 0);
    return h;
}
HWND btn(const wchar_t *s, int id, int x, int y, int w, int h = 34) {
    return control(L"BUTTON", s, BS_OWNERDRAW, id, x, y, w, h);
}
HFONT font(int size, int weight) {
    return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}
void setup() {
    body = font(15, 400);
    small = font(13, 500);
    title = font(23, 650);
    button = font(15, 600);
    canvas = CreateSolidBrush(paper);
    pluginBox = combo(Plugin, 124, 84, 334);
    btn(L"Öffnen …", Browse, 470, 84, 90, 31);
    midiBox = combo(Midi, 124, 130, 334);
    btn(L"Neu suchen", Refresh, 470, 130, 90, 31);
    outputBox = combo(Output, 124, 176, 436);
    sizeBox = combo(Size, 124, 222, 128);
    int size = GetPrivateProfileIntW(L"Player", L"Buffer", 0, ini.c_str()), ix = 0;
    for (int i = 0; i < 8; i++) {
        if (sizes[i] == size)
            ix = i;
        add(sizeBox, i ? to_wstring(sizes[i]) : L"Auto");
    }
    select(sizeBox, ix);
    gainBar = control(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS, Gain, 335, 224, 171, 30);
    volume = std::clamp((int)GetPrivateProfileIntW(L"Player", L"Gain", 50, ini.c_str()), 0, 100);
    SendMessageW(gainBar, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
    SendMessageW(gainBar, TBM_SETPOS, TRUE, volume);
    synth.gain = volume / 100.f;
    openEditor = btn(L"Plugin öffnen", ShowEditor, 24, 283, 150, 38);
    play = btn(L"Testnote", Test, 185, 283, 111, 38);
    panic = btn(L"Alle Noten aus", Panic, 307, 283, 139, 38);
    retry = btn(L"Neustart", Retry, 457, 283, 103, 38);
    enable();
    scanDevices();
    DragAcceptFiles(mainWnd, TRUE);
    SetTimer(mainWnd, 1, 50, nullptr);
    PostMessageW(mainWnd, autoStart, 0, 0);
}
void fill(HDC dc, RECT r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}
RECT area(int x, int y, int w, int h) { return {px(x), px(y), px(x + w), px(y + h)}; }
void label(HDC dc, const wstring &s, RECT r, HFONT f, COLORREF c, UINT align = DT_LEFT) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    auto old = SelectObject(dc, f);
    DrawTextW(dc, s.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | align);
    SelectObject(dc, old);
}
void paint() {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(mainWnd, &ps);
    fill(dc, area(0, 0, width, height), paper);
    fill(dc, area(0, 0, width, 64), navy);
    int h[] = {10, 23, 34, 16, 26, 10};
    for (int i = 0; i < 6; i++)
        fill(dc, area(24 + i * 6, 32 - h[i] / 2, 4, h[i]), mint);
    label(dc, L"MiniHost", area(74, 0, 140, 64), title, RGB(255, 255, 255));
    label(dc, L"MIDI", area(302, 0, 46, 64), small, midiFlash ? mint : RGB(170, 185, 200));
    fill(dc, area(344, 29, 6, 6), midiFlash ? mint : RGB(76, 92, 109));
    label(dc, L"OUT", area(375, 0, 40, 64), small, RGB(170, 185, 200));
    for (int i = 0; i < 24; i++)
        fill(dc, area(418 + i * 6, 26, 4, 12),
             i < meter * 24 ? (i >= 22 ? RGB(255, 177, 99) : mint) : RGB(56, 74, 92));
    const wchar_t *names[] = {L"Instrument", L"MIDI-Eingang", L"Audioausgang", L"Puffer"};
    for (int i = 0; i < 4; i++)
        label(dc, names[i], area(24, 84 + 46 * i, 100, 31), body, navy);
    label(dc, L"Pegel", area(281, 222, 55, 31), body, navy);
    label(dc, to_wstring(volume) + L" %", area(505, 222, 55, 31), body, navy, DT_RIGHT);
    fill(dc, area(24, 268, 536, 1), RGB(215, 222, 230));
    fill(dc, area(0, 338, width, 46), RGB(231, 237, 242));
    fill(dc, area(24, 358, 7, 7), isError ? red : audio.running ? teal : muted);
    label(dc, status, area(42, 338, 524, 46), body, isError ? red : navy);
    EndPaint(mainWnd, &ps);
}
void drawButton(DRAWITEMSTRUCT *item) {
    auto dc = item->hDC;
    RECT r = item->rcItem;
    bool off = item->itemState & ODS_DISABLED, down = item->itemState & ODS_SELECTED,
         primary = item->CtlID == ShowEditor;
    COLORREF bg = off       ? RGB(231, 236, 240)
                  : primary ? (down ? RGB(0, 77, 68) : teal)
                            : (down ? RGB(193, 207, 218) : RGB(220, 229, 236));
    fill(dc, r, paper);
    SetDCBrushColor(dc, bg);
    auto br = SelectObject(dc, GetStockObject(DC_BRUSH)), pen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, 0, 0, r.right, r.bottom, px(10), px(10));
    SelectObject(dc, br);
    SelectObject(dc, pen);
    wchar_t text[128];
    GetWindowTextW(item->hwndItem, text, 128);
    label(dc, text, r, button, off ? RGB(128, 142, 154) : primary ? RGB(255, 255, 255) : navy, DT_CENTER);
    if (item->itemState & ODS_FOCUS) {
        InflateRect(&r, -px(3), -px(3));
        DrawFocusRect(dc, &r);
    }
}
void command(int id, int event) {
    if (busy)
        return;
    if (event == CBN_SELCHANGE) {
        if (id == Output && sel(outputBox) < 0)
            return;
        if (id == Size && sel(sizeBox) < 0)
            return;
        if (id == Plugin) {
            int i = sel(pluginBox);
            if (i > 0) {
                auto selectedPath = plugins[i - 1];
                choose(selectedPath);
            } else {
                unload();
                path.clear();
                save(L"Instrument", L"");
                report(L"Instrument auswählen.");
            }
        }
        if (id == Midi) {
            synth.host.panic = true;
            save(L"MIDI", selected(midiBox));
            startMidi();
            showStatus();
        }
        if (id == Output || id == Size) {
            save(L"Output", outputs.at(sel(outputBox)).id);
            save(L"Buffer", to_wstring(sizes[sel(sizeBox)]));
            start();
        }
    }
    if (event != BN_CLICKED)
        return;
    switch (id) {
    case Browse:
        browse();
        break;
    case ShowEditor:
        showView(true);
        break;
    case Test:
        if (KillTimer(mainWnd, 2))
            synth.host.keys.push(0x003c80);
        synth.host.keys.push(0x603c90);
        SetTimer(mainWnd, 2, 520, nullptr);
        break;
    case Panic:
        KillTimer(mainWnd, 2);
        synth.host.panic = true;
        break;
    case Retry:
        start();
        break;
    case Refresh: {
        bool wasLoaded = loaded;
        scanDevices();
        scan(false);
        if (wasLoaded)
            start();
        break;
    }
    }
}
void tick() {
    if (busy || !loaded)
        return;
    if (audio.disconnected.exchange(false) || synth.fault.exchange(false)) {
        closeMidi();
        audio.stop();
        enable();
        report(L"Audio unterbrochen. Ausgang prüfen und „Neustart“ wählen.", true);
    }
    if (midiActivity.exchange(false))
        midiFlash = 4;
    else if (midiFlash)
        --midiFlash;
    float p = synth.peak.exchange(0);
    meter = std::max(meter * .85f, p > 0 ? std::max(0.f, 1.f + std::log10(p) / 3.f) : 0.f);
    redraw(0, 64);
    synth.update();
    int flags = synth.host.restart.exchange(0);
    if (flags & kReloadComponent) {
        auto copy = path;
        choose(copy);
        return;
    }
    if (flags & kParamValuesChanged && synth.ctrl) {
        ParameterInfo info{};
        for (int i = 0; i < synth.ctrl->getParameterCount(); ++i)
            if (synth.ctrl->getParameterInfo(i, info) == kResultOk &&
                !(info.flags & ParameterInfo::kIsReadOnly))
                synth.host.edits.push({info.id, synth.ctrl->getParamNormalized(info.id)});
    }
    if (audio.running && (flags & (kIoChanged | kMidiCCAssignmentChanged))) {
        static ULONGLONG lastChange = 0;
        const auto now = GetTickCount64();
        if (now - lastChange > 750) {
            lastChange = now;
            start();
        }
    }
}
LRESULT CALLBACK editorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
LRESULT CALLBACK mainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        mainWnd = h;
        setup();
        return 0;
    case autoStart:
        scan(true);
        return 0;
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        wchar_t file[4096]{};
        DragQueryFileW(drop, 0, file, 4096);
        DragFinish(drop);
        if (isVst(file))
            choose(file);
        else
            report(L"Bitte eine .vst3-Datei oder einen .vst3-Ordner ablegen.", true);
        return 0;
    }
    case WM_COMMAND:
        command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_TIMER:
        if (wp == 1)
            tick();
        if (wp == 2) {
            KillTimer(h, 2);
            synth.host.keys.push(0x003c80);
        }
        return 0;
    case WM_HSCROLL:
        if ((HWND)lp == gainBar) {
            volume = (int)SendMessageW(gainBar, TBM_GETPOS, 0, 0);
            synth.gain = volume / 100.f;
            redraw(222, 255);
        }
        return 0;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)wp, paper);
        return (LRESULT)canvas;
    case WM_PAINT:
        paint();
        return 0;
    case WM_DRAWITEM:
        drawButton((DRAWITEMSTRUCT *)lp);
        return TRUE;
    case WM_CLOSE:
        if (!busy) {
            busy = true;
            KillTimer(h, 1);
            save(L"Gain", to_wstring(volume));
            unload();
            DestroyWindow(h);
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
int run(HINSTANCE mod, int show) {
    instance = mod;
    SetProcessDPIAware();
    HDC screen = GetDC(nullptr);
    dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    INITCOMMONCONTROLSEX init{sizeof init, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&init);
    wchar_t exe[4096]{};
    GetModuleFileNameW(nullptr, exe, 4096);
    root = exe;
    root.resize(root.find_last_of(L'\\') + 1);
    ini = root + L"settings.ini";
    if (!exists(ini)) {
        auto file = _wfopen(ini.c_str(), L"wb");
        if (file) {
            fputc(255, file);
            fputc(254, file);
            fclose(file);
        } else
            MessageBoxW(nullptr,
                        L"Der Ordner ist schreibgeschützt. Einstellungen können nicht gespeichert werden.",
                        L"MiniHost", MB_OK | MB_ICONWARNING);
    }
    WNDCLASSEXW wc{sizeof wc};
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpfnWndProc = mainProc;
    wc.lpszClassName = L"MiniHostWindow";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = editorProc;
    wc.lpszClassName = L"MiniHostEditor";
    RegisterClassExW(&wc);
    RECT r = area(0, 0, width, height);
    AdjustWindowRectEx(&r, style, FALSE, 0);
    HWND h = CreateWindowExW(0, L"MiniHostWindow", L"MiniHost  ·  VST3 Player", style | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr,
                             nullptr, instance, nullptr);
    if (!h)
        return 1;
    ShowWindow(h, show);
    UpdateWindow(h);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if ((msg.hwnd == h || IsChild(h, msg.hwnd)) && IsDialogMessageW(h, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (HFONT f : {body, small, title, button})
        DeleteObject(f);
    DeleteObject(canvas);
    return 0;
}
} // namespace app
int WINAPI wWinMain(HINSTANCE mod, HINSTANCE, LPWSTR, int show) {
    HRESULT co = OleInitialize(nullptr);
    int result = app::run(mod, show);
    if (SUCCEEDED(co))
        OleUninitialize();
    return result;
}
