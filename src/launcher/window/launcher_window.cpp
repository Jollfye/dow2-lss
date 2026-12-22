#include "launcher_window.h"
#include "launcher_text.h"
#include "../../utils/windows_display.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

using std::max;
using std::min;

#include <objidl.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shobjidl.h>
#include <shellapi.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef PixelFormat32bppPARGB
#define PixelFormat32bppPARGB 0xE200A
#endif

namespace lss_launcher {
namespace {

constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
    WS_MINIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN;
constexpr UINT kApplyState = WM_APP + 1;
constexpr UINT kAutoJoinTrigger = WM_APP + 2;
constexpr UINT kRemoteUpdateReadyToSwap = WM_APP + 4;
constexpr UINT kStartupActionTrigger = WM_APP + 5;
constexpr UINT_PTR kGameSessionTimer = 1;
constexpr UINT_PTR kAnimationTimer = 2;
constexpr UINT kGameSessionPollMs = 1000;
constexpr UINT kAnimationFrameMs = 33;
constexpr int kDefaultWidth = 768;
constexpr int kDefaultHeight = 640;
constexpr int kMinWidth = 720;
constexpr int kMinHeight = 598;
constexpr int kHeroHeight = 186;
constexpr int kJoinPanelTop = 302;
constexpr int kJoinPanelHeight = 84;
constexpr int kStatusPanelTop = 396;
constexpr int kEmberCount = 28;
constexpr unsigned kBannerResourceId = 201;

constexpr wchar_t kKofiUrl[] = L"https://ko-fi.com/jollfye";
constexpr wchar_t kDiscordUrl[] = L"https://discord.gg/8ZEjjFJNh2";
constexpr wchar_t kWebsiteUrl[] = L"https://jollfye.github.io/dow2-lss/";
constexpr wchar_t kFsPatreonUrl[] = L"https://www.patreon.com/c/ScenarioGames";
constexpr wchar_t kFsDiscordUrl[] = L"https://discord.gg/sHh8XpHWvm";

enum ControlId {
    kFolder = 101,
    kBrowse,
    kApply,
    kJoinInput,
    kJoinButton,
    kPrimary,
    kReinstall,
    kRemoveSettings,
    kRemove,
    kLanguage,
    kKofi,
    kDiscord,
    kWebsite,
    kFsPatreon,
    kFsDiscord
};

enum ButtonSlot {
    kBtnBrowse = 0,
    kBtnApply,
    kBtnJoin,
    kBtnPrimary,
    kBtnReinstall,
    kBtnRemove,
    kBtnKofi,
    kBtnDiscord,
    kBtnWebsite,
    kBtnFsPatreon,
    kBtnFsDiscord,
    kBtnCount
};

bool IsLinkButtonId(int id) {
    return id == kKofi || id == kDiscord || id == kWebsite || id == kFsPatreon || id == kFsDiscord;
}

void OpenExternalUrl(HWND owner, const wchar_t* url) {
    if (!url || !*url) return;
    ShellExecuteW(owner, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

struct WindowText {
    const wchar_t* language_name;
    const wchar_t* language;
    const wchar_t* game_folder;
    const wchar_t* browse;
    const wchar_t* apply;
    const wchar_t* join_lobby;
    const wchar_t* join_placeholder;
    const wchar_t* join_button;
    const wchar_t* install;
    const wchar_t* update;
    const wchar_t* play;
    const wchar_t* cancel;
    const wchar_t* reinstall;
    const wchar_t* remove;
    const wchar_t* remove_settings;
    const wchar_t* folder_pending;
    const wchar_t* browse_title;
    const wchar_t* browse_error;
    const wchar_t* kofi_button;
    const wchar_t* discord_button;
    const wchar_t* website_button;
    const wchar_t* fs_patreon_button;
    const wchar_t* fs_discord_button;
};

constexpr WindowText kWindowText[] = {
    {L"English", L"Language", L"Game folder", L"&Browse…", L"&Apply",
     L"Join lobby", L"Paste invite link or 8-character code…", L"&Join",
     L"&Install", L"&Update", L"&Play", L"&Cancel",
     L"Reinsta&ll", L"&Remove", L"Remove &settings (INI)",
     L"Apply the new game folder to continue.",
     L"Choose the Dawn of War II: Retribution game folder",
     L"Windows could not open the game folder picker.",
     L"Support on Ko-fi", L"Discord", L"Website", L"FS Patreon", L"FS Discord"},
    {L"Русский", L"Язык", L"Папка игры", L"Обзор…", L"Применить",
     L"Войти в лобби", L"Вставьте ссылку-приглашение или 8-символьный код…", L"&Войти",
     L"Установить", L"Обновить", L"Играть", L"Отмена",
     L"Переустановить", L"Удалить", L"Удалить настройки (INI)",
     L"Подтвердите новую папку игры.",
     L"Выберите папку игры Dawn of War II: Retribution",
     L"Windows не удалось открыть окно выбора папки игры.",
     L"Поддержать на Ko-fi", L"Discord", L"Сайт", L"FS Patreon", L"FS Discord"},
    {L"Français", L"Langue", L"Dossier du jeu", L"Parcourir…", L"Valider",
     L"Rejoindre un salon", L"Collez le lien d’invitation ou le code à 8 caractères…", L"&Rejoindre",
     L"Installer", L"Mettre à jour", L"Jouer", L"Annuler",
     L"Réinstaller", L"Supprimer", L"Supprimer les réglages (INI)",
     L"Validez le nouveau dossier du jeu pour continuer.",
     L"Choisir le dossier de Dawn of War II: Retribution",
     L"Windows n’a pas pu ouvrir la fenêtre de sélection du dossier.",
     L"Soutenir sur Ko-fi", L"Discord", L"Site web", L"FS Patreon", L"FS Discord"},
    {L"Deutsch", L"Sprache", L"Spielordner", L"Durchsuchen…", L"Übernehmen",
     L"Lobby beitreten", L"Einladungslink oder 8-stelligen Code einfügen…", L"&Beitreten",
     L"Installieren", L"Aktualisieren", L"Spielen", L"Abbrechen",
     L"Neu installieren", L"Entfernen", L"Einstellungen löschen (INI)",
     L"Übernimm den neuen Spielordner, um fortzufahren.",
     L"Spielordner von Dawn of War II: Retribution auswählen",
     L"Windows konnte die Ordnerauswahl nicht öffnen.",
     L"Auf Ko-fi unterstützen", L"Discord", L"Website", L"FS Patreon", L"FS Discord"},
    {L"Español", L"Idioma", L"Carpeta del juego", L"Examinar…", L"Aplicar",
     L"Unirse a la sala", L"Pega el enlace de invitación o el código de 8 caracteres…", L"&Unirse",
     L"Instalar", L"Actualizar", L"Jugar", L"Cancelar",
     L"Reinstalar", L"Eliminar", L"Eliminar ajustes (INI)",
     L"Aplica la nueva carpeta del juego para continuar.",
     L"Elegir la carpeta de Dawn of War II: Retribution",
     L"Windows no pudo abrir el selector de carpetas.",
     L"Apoyar en Ko-fi", L"Discord", L"Sitio web", L"FS Patreon", L"FS Discord"},
    {L"Italiano", L"Lingua", L"Cartella del gioco", L"Sfoglia…", L"Applica",
     L"Unisciti alla lobby", L"Incolla il link d’invito o il codice di 8 caratteri…", L"&Unisciti",
     L"Installa", L"Aggiorna", L"Gioca", L"Annulla",
     L"Reinstalla", L"Rimuovi", L"Rimuovi impostazioni (INI)",
     L"Applica la nuova cartella del gioco per continuare.",
     L"Scegli la cartella di Dawn of War II: Retribution",
     L"Windows non ha potuto aprire la finestra di selezione della cartella.",
     L"Supporta su Ko-fi", L"Discord", L"Sito web", L"FS Patreon", L"FS Discord"},
    {L"Čeština", L"Jazyk", L"Složka hry", L"Procházet…", L"Použít",
     L"Připojit se do lobby", L"Vlož odkaz na pozvánku nebo 8znakový kód…", L"&Připojit",
     L"Nainstalovat", L"Aktualizovat", L"Hrát", L"Zrušit",
     L"Přeinstalovat", L"Odstranit", L"Odstranit nastavení (INI)",
     L"Potvrď novou složku hry.",
     L"Vyber složku hry Dawn of War II: Retribution",
     L"Windows nemohl otevřít dialog pro výběr složky hry.",
     L"Podpořit na Ko-fi", L"Discord", L"Web", L"FS Patreon", L"FS Discord"},
    {L"繁體中文", L"語言", L"遊戲資料夾", L"瀏覽…", L"套用",
     L"加入大廳", L"貼上邀請連結或 8 位代碼…", L"加入(&J)",
     L"安裝", L"更新", L"開始遊戲", L"取消",
     L"重新安裝", L"移除", L"移除設定（INI）",
     L"請套用新的遊戲資料夾以繼續。",
     L"選擇 Dawn of War II: Retribution 的遊戲資料夾",
     L"Windows 無法開啟資料夾選擇視窗。",
     L"前往 Ko-fi 贊助", L"Discord", L"官方網站", L"FS Patreon", L"FS Discord"},
    {L"Polski", L"Język", L"Folder gry", L"Przeglądaj…", L"Zastosuj",
     L"Dołącz do lobby", L"Wklej link z zaproszeniem lub 8-znakowy kod…", L"&Dołącz",
     L"Zainstaluj", L"Zaktualizuj", L"Graj", L"Anuluj",
     L"Zainstaluj ponownie", L"Usuń", L"Usuń ustawienia (INI)",
     L"Zatwierdź nowy folder gry, aby kontynuować.",
     L"Wybierz folder gry Dawn of War II: Retribution",
     L"System Windows nie mógł otworzyć okna wyboru folderu.",
     L"Wesprzyj na Ko-fi", L"Discord", L"Strona WWW", L"FS Patreon", L"FS Discord"},
    {L"Magyar", L"Nyelv", L"Játékmappa", L"Tallózás…", L"Alkalmaz",
     L"Csatlakozás lobbihoz", L"Illeszd be a meghívólinket vagy a 8 karakteres kódot…", L"&Csatlakozás",
     L"Telepítés", L"Frissítés", L"Játék", L"Mégse",
     L"Újratelepítés", L"Eltávolítás", L"Beállítások törlése (INI)",
     L"A folytatáshoz alkalmazd az új játékmappát.",
     L"Válaszd ki a Dawn of War II: Retribution játékmappáját",
     L"A Windows nem tudta megnyitni a mappaválasztót.",
     L"Támogatás Ko-fi-n", L"Discord", L"Weboldal", L"FS Patreon", L"FS Discord"},
};
constexpr size_t kLanguageCount = sizeof(kWindowText) / sizeof(kWindowText[0]);
static_assert(kLanguageCount == static_cast<size_t>(LauncherLanguage::Hungarian) + 1);

size_t LanguageIndex(LauncherLanguage language) {
    const size_t index = static_cast<size_t>(language);
    return index < kLanguageCount ? index : 0;
}

struct Palette {
    COLORREF background;
    COLORREF panel_top;
    COLORREF panel_bottom;
    COLORREF field;
    COLORREF border;
    COLORREF inner_bevel;
    COLORREF text;
    COLORREF header_text;
    COLORREF subdued;
    // Primary CTA metallic bronze-amber (Retribution) or seared crimson-brass (FinalStand).
    COLORREF cta_top;
    COLORREF cta_bottom;
    COLORREF cta_edge;
    COLORREF cta_edge_hot;
    COLORREF cta_text;
    // Secondary tactical armor buttons (verdigris-teal vs cold steel-blue).
    COLORREF sec_top;
    COLORREF sec_bottom;
    COLORREF sec_edge;
    COLORREF sec_edge_hot;
    // Destructive button & plaque accents.
    COLORREF danger_top;
    COLORREF danger_bottom;
    COLORREF danger_edge;
    COLORREF brass;
    COLORREF spark_core;
    COLORREF spark_tail;
    COLORREF ready;
    COLORREF warning;
    COLORREF error;
};

bool HighContrast() {
    HIGHCONTRASTW setting{};
    setting.cbSize = sizeof(setting);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, setting.cbSize, &setting, 0) &&
        (setting.dwFlags & HCF_HIGHCONTRASTON);
}

Palette WindowPalette(LauncherTheme theme) {
    if (HighContrast()) {
        const COLORREF win = GetSysColor(COLOR_WINDOW);
        const COLORREF txt = GetSysColor(COLOR_WINDOWTEXT);
        const COLORREF gray = GetSysColor(COLOR_GRAYTEXT);
        const COLORREF hi = GetSysColor(COLOR_HIGHLIGHT);
        const COLORREF hitxt = GetSysColor(COLOR_HIGHLIGHTTEXT);
        return {win, win, win, win, txt, gray, txt, txt, gray,
                hi, hi, txt, txt, hitxt,
                win, win, txt, hi,
                win, win, txt, hi, hi, hi,
                txt, txt, txt};
    }
    if (theme == LauncherTheme::FinalStand) {
        return {RGB(10, 11, 13), RGB(27, 28, 32), RGB(16, 17, 21), RGB(11, 12, 15),
                RGB(86, 75, 65), RGB(47, 42, 37), RGB(236, 231, 222), RGB(222, 198, 166), RGB(154, 152, 146),
                RGB(124, 30, 23), RGB(56, 10, 7), RGB(219, 111, 55), RGB(246, 148, 82), RGB(250, 243, 236),
                RGB(28, 35, 43), RGB(15, 20, 26), RGB(88, 134, 174), RGB(126, 177, 218),
                RGB(38, 20, 21), RGB(20, 10, 11), RGB(194, 74, 68), RGB(226, 153, 74),
                RGB(246, 154, 72), RGB(130, 172, 214),
                RGB(90, 200, 150), RGB(232, 168, 59), RGB(223, 94, 89)};
    }
    return {RGB(8, 12, 14), RGB(19, 34, 40), RGB(11, 20, 24), RGB(9, 17, 21),
            RGB(63, 91, 100), RGB(36, 57, 64), RGB(236, 232, 222), RGB(219, 192, 124), RGB(152, 170, 172),
            RGB(143, 74, 13), RGB(62, 27, 4), RGB(226, 160, 54), RGB(255, 190, 88), RGB(250, 244, 230),
            RGB(21, 42, 47), RGB(11, 22, 26), RGB(63, 168, 149), RGB(102, 223, 199),
            RGB(36, 22, 24), RGB(19, 11, 12), RGB(194, 74, 68), RGB(207, 173, 94),
            RGB(245, 178, 78), RGB(214, 74, 58),
            RGB(90, 200, 150), RGB(232, 168, 59), RGB(223, 94, 89)};
}

Gdiplus::Color Argb(BYTE alpha, COLORREF rgb) {
    return Gdiplus::Color(alpha, GetRValue(rgb), GetGValue(rgb), GetBValue(rgb));
}

COLORREF BlendRgb(COLORREF a, COLORREF b, float t) {
    const float u = max(0.0f, min(1.0f, t));
    const auto mix = [u](BYTE x, BYTE y) -> BYTE {
        return static_cast<BYTE>(static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * u + 0.5f);
    };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

void AddChamferRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float cut) {
    const float c = max(0.0f, min(cut, min(w * 0.45f, h * 0.45f)));
    if (c <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const Gdiplus::PointF pts[8] = {
        {x + c, y}, {x + w - c, y},
        {x + w, y + c}, {x + w, y + h - c},
        {x + w - c, y + h}, {x + c, y + h},
        {x, y + h - c}, {x, y + c}
    };
    path.AddPolygon(pts, 8);
}

void UpdateWindowChrome(HWND window) {
    const BOOL dark = HighContrast() ? FALSE : TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const DWORD corner_pref = HighContrast() ? 0u : 1u; // DWMWCP_DONOTROUND keeps crisp industrial angles on Win11
    DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corner_pref, sizeof(corner_pref));
}

void ApplyControlTheme(HWND control, const wchar_t* theme_name) {
    using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, const wchar_t*, const wchar_t*);
    HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
    if (!uxtheme) uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) return;
    const auto set_theme = reinterpret_cast<SetWindowThemeFn>(
        reinterpret_cast<void*>(GetProcAddress(uxtheme, "SetWindowTheme")));
    if (set_theme) set_theme(control, theme_name, nullptr);
}

HBRUSH Brush(HDC dc, COLORREF color) {
    SetDCBrushColor(dc, color);
    return static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
}

int SystemDpi() {
    HDC dc = GetDC(nullptr);
    if (!dc) return 96;
    const int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    return dpi > 0 ? dpi : 96;
}

RECT WindowBounds(int width, int height, int dpi) {
    RECT bounds{0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
    AdjustWindowRectEx(&bounds, kWindowStyle, FALSE, 0);
    return bounds;
}

std::unique_ptr<Gdiplus::Bitmap> LoadEmbeddedPng(HINSTANCE instance, unsigned resource_id) {
    HRSRC found = FindResourceW(instance, MAKEINTRESOURCEW(resource_id), MAKEINTRESOURCEW(10));
    if (!found) return nullptr;
    const DWORD size = SizeofResource(instance, found);
    HGLOBAL loaded = LoadResource(instance, found);
    const void* bytes = loaded ? LockResource(loaded) : nullptr;
    if (!bytes || !size) return nullptr;

    HGLOBAL buffer = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!buffer) return nullptr;
    void* locked = GlobalLock(buffer);
    if (!locked) {
        GlobalFree(buffer);
        return nullptr;
    }
    std::memcpy(locked, bytes, size);
    GlobalUnlock(buffer);

    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(buffer, TRUE, &stream)) || !stream) {
        GlobalFree(buffer);
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> decoded(Gdiplus::Bitmap::FromStream(stream, FALSE));
    stream->Release();
    if (!decoded || decoded->GetLastStatus() != Gdiplus::Ok ||
        decoded->GetWidth() == 0 || decoded->GetHeight() == 0) {
        return nullptr;
    }

    const INT w = static_cast<INT>(decoded->GetWidth());
    const INT h = static_cast<INT>(decoded->GetHeight());
    auto copy = std::make_unique<Gdiplus::Bitmap>(w, h, PixelFormat32bppPARGB);
    if (!copy || copy->GetLastStatus() != Gdiplus::Ok) return nullptr;
    Gdiplus::Graphics graphics(copy.get());
    graphics.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
    graphics.DrawImage(decoded.get(), 0, 0, w, h);
    return copy;
}

HRESULT PickGameFolder(HWND owner, const wchar_t* title, const std::wstring& current,
                       std::wstring* folder) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized)) return initialized;

    IFileOpenDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(result)) {
        FILEOPENDIALOGOPTIONS options{};
        result = dialog->GetOptions(&options);
        if (SUCCEEDED(result)) {
            result = dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                        FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
        }
        if (SUCCEEDED(result)) {
            dialog->SetTitle(title);
            if (!current.empty()) {
                IShellItem* start = nullptr;
                if (SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_PPV_ARGS(&start)))) {
                    dialog->SetFolder(start);
                    start->Release();
                }
            }
            result = dialog->Show(owner);
        }
        if (SUCCEEDED(result)) {
            IShellItem* item = nullptr;
            result = dialog->GetResult(&item);
            if (SUCCEEDED(result)) {
                PWSTR path = nullptr;
                result = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                if (SUCCEEDED(result) && path) *folder = path;
                CoTaskMemFree(path);
                item->Release();
            }
        }
        dialog->Release();
    }
    CoUninitialize();
    return result;
}

void DrawLinkButtonIcon(Gdiplus::Graphics& g, int ctl_id, float ix, float iy, float size,
                        COLORREF icon_color, COLORREF eye_color) {
    const float s = size / 24.0f;
    const auto px = [ix, s](float vx) { return ix + vx * s; };
    const auto py = [iy, s](float vy) { return iy + vy * s; };
    const float stroke = max(1.1f, size * 0.095f);

    if (ctl_id == kKofi) {
        Gdiplus::Pen pen(Argb(255, icon_color), stroke);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        // Handle C-arc on right side of mug.
        g.DrawArc(&pen, px(15.2f), py(8.5f), 5.6f * s, 7.0f * s, -90.0f, 180.0f);
        // Mug body matching site/index.html.
        Gdiplus::GraphicsPath cup;
        cup.AddLine(px(2.5f), py(7.5f), px(17.5f), py(7.5f));
        cup.AddLine(px(17.5f), py(7.5f), px(17.5f), py(15.0f));
        cup.AddArc(px(12.5f), py(14.0f), 5.0f * s, 5.5f * s, 0.0f, 90.0f);
        cup.AddLine(px(15.0f), py(19.5f), px(5.0f), py(19.5f));
        cup.AddArc(px(2.5f), py(14.0f), 5.0f * s, 5.5f * s, 90.0f, 90.0f);
        cup.CloseFigure();
        g.DrawPath(&pen, &cup);
        // Solid heart centered inside mug.
        Gdiplus::SolidBrush fill(Argb(255, icon_color));
        g.FillEllipse(&fill, px(6.1f), py(10.0f), 4.2f * s, 4.2f * s);
        g.FillEllipse(&fill, px(9.7f), py(10.0f), 4.2f * s, 4.2f * s);
        const Gdiplus::PointF tip[3] = {
            {px(6.4f), py(12.7f)}, {px(13.6f), py(12.7f)}, {px(10.0f), py(16.9f)}
        };
        g.FillPolygon(&fill, tip, 3);
        return;
    }

    if (ctl_id == kWebsite) {
        Gdiplus::Pen pen(Argb(255, icon_color), max(1.0f, size * 0.085f));
        g.DrawEllipse(&pen, px(2.5f), py(2.5f), 19.0f * s, 19.0f * s);
        g.DrawLine(&pen, px(2.5f), py(12.0f), px(21.5f), py(12.0f));
        g.DrawEllipse(&pen, px(7.8f), py(2.5f), 8.4f * s, 19.0f * s);
        return;
    }

    if (ctl_id == kFsPatreon) {
        Gdiplus::SolidBrush fill(Argb(255, icon_color));
        g.FillRectangle(&fill, px(3.0f), py(3.5f), 3.8f * s, 17.0f * s);
        g.FillEllipse(&fill, px(9.4f), py(3.5f), 11.4f * s, 11.4f * s);
        return;
    }

    if (ctl_id == kDiscord || ctl_id == kFsDiscord) {
        Gdiplus::SolidBrush fill(Argb(255, icon_color));
        Gdiplus::GraphicsPath clyde;
        clyde.AddLine(px(6.2f), py(5.8f), px(9.2f), py(5.0f));
        clyde.AddLine(px(9.2f), py(5.0f), px(10.2f), py(6.6f));
        clyde.AddLine(px(10.2f), py(6.6f), px(13.8f), py(6.6f));
        clyde.AddLine(px(13.8f), py(6.6f), px(14.8f), py(5.0f));
        clyde.AddLine(px(14.8f), py(5.0f), px(17.8f), py(5.8f));
        clyde.AddBezier(px(17.8f), py(5.8f), px(21.2f), py(8.6f), px(22.4f), py(13.5f), px(21.3f), py(18.0f));
        clyde.AddLine(px(21.3f), py(18.0f), px(17.6f), py(19.6f));
        clyde.AddLine(px(17.6f), py(19.6f), px(16.0f), py(17.6f));
        clyde.AddLine(px(16.0f), py(17.6f), px(8.0f), py(17.6f));
        clyde.AddLine(px(8.0f), py(17.6f), px(6.4f), py(19.6f));
        clyde.AddLine(px(6.4f), py(19.6f), px(2.7f), py(18.0f));
        clyde.AddBezier(px(2.7f), py(18.0f), px(1.6f), py(13.5f), px(2.8f), py(8.6f), px(6.2f), py(5.8f));
        clyde.CloseFigure();
        g.FillPath(&fill, &clyde);
        Gdiplus::SolidBrush eye(Argb(255, eye_color));
        g.FillEllipse(&eye, px(7.2f), py(10.6f), 3.1f * s, 3.8f * s);
        g.FillEllipse(&eye, px(13.7f), py(10.6f), 3.1f * s, 3.8f * s);
    }
}

struct Ember {
    float x{};
    float y{};
    float vx{};
    float vy{};
    float radius{};
    float phase{};
    float alpha{};
    bool secondary{};
};

struct GdiplusScope {
    ULONG_PTR token{};
    bool active{};

    GdiplusScope() {
        Gdiplus::GdiplusStartupInput input;
        active = Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
    }

    ~GdiplusScope() {
        if (active) Gdiplus::GdiplusShutdown(token);
    }

    GdiplusScope(const GdiplusScope&) = delete;
    GdiplusScope& operator=(const GdiplusScope&) = delete;
};

} // namespace

struct LauncherWindow::Impl {
    Impl(HINSTANCE instance, const wchar_t* title, LauncherViewState initial,
         const LauncherActionHandler& controller, bool has_gdiplus)
        : instance(instance), product_title(title), handler(controller),
          state(std::move(initial)), view(*this), colors(WindowPalette(state.theme)),
          has_gdiplus(has_gdiplus) {
        auto_join.Arm(state.auto_trigger_join);
        state.auto_trigger_join = false;
        if (has_gdiplus) source_banner = LoadEmbeddedPng(instance, kBannerResourceId);
        InitEmbers();
    }

    ~Impl() {
        ReleaseBackbuffer();
        if (emblem_icon) DestroyIcon(emblem_icon);
        if (large_icon) DestroyIcon(large_icon);
        if (small_icon) DestroyIcon(small_icon);
        if (body_font) DeleteObject(body_font);
        if (bold_font) DeleteObject(bold_font);
        if (button_font) DeleteObject(button_font);
        if (button_bold_font) DeleteObject(button_bold_font);
        if (link_font) DeleteObject(link_font);
        if (badge_font) DeleteObject(badge_font);
        if (subtitle_font) DeleteObject(subtitle_font);
        if (title_font) DeleteObject(title_font);
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    HINSTANCE instance;
    const wchar_t* product_title;
    const LauncherActionHandler& handler;
    LauncherViewState state;
    LauncherWindow view;
    HWND window{};
    HWND language{}, folder{}, browse{}, apply{}, join_input{}, join_button{}, primary{}, reinstall{}, remove_settings{}, remove{};
    HWND kofi{}, discord{}, website{}, fs_patreon{}, fs_discord{}, tooltip{};
    HFONT body_font{}, bold_font{}, button_font{}, button_bold_font{}, link_font{}, badge_font{}, subtitle_font{}, title_font{};
    HICON large_icon{}, small_icon{}, emblem_icon{};
    int dpi{SystemDpi()};
    Palette colors;
    bool has_gdiplus{};
    bool handling_request{};
    bool picking_folder{};
    bool confirming_remove{};
    bool applying_folder{};
    bool edited_folder{};
    bool join_was_empty{true};
    bool initial_show_complete{false};
    bool deferred_remote_check{false};
    bool deferred_ready_to_swap{false};
    AutoJoinTriggerState auto_join{};
    std::wstring queued_copydata_uri;

    std::unique_ptr<Gdiplus::Bitmap> source_banner;
    std::unique_ptr<Gdiplus::Bitmap> scaled_banner;
    int cached_banner_w{};
    int cached_banner_h{};
    LauncherTheme cached_banner_theme{LauncherTheme::Retribution};

    HDC back_dc{};
    HBITMAP back_bitmap{};
    HBITMAP back_old{};
    int back_w{};
    int back_h{};

    Ember embers[kEmberCount]{};
    float anim_time{};
    float button_hover[kBtnCount]{};
    bool button_hot[kBtnCount]{};
    bool anim_timer_running{};

    SRWLOCK state_lock = SRWLOCK_INIT;
    HWND state_target{};
    bool state_queued{};
    LauncherViewState queued_state;

    int Scale(int logical) const { return MulDiv(logical, dpi, 96); }

    RECT ClientArea() const {
        RECT area{};
        GetClientRect(window, &area);
        area.right = MulDiv(area.right, 96, dpi);
        area.bottom = MulDiv(area.bottom, 96, dpi);
        return area;
    }

    RECT Pixels(int left, int top, int right, int bottom) const {
        return {Scale(left), Scale(top), Scale(right), Scale(bottom)};
    }

    void InitEmbers() {
        unsigned seed = state.theme == LauncherTheme::FinalStand ? 0x91C3A7u : 0xB4193Fu;
        auto next_unit = [&seed]() -> float {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<float>((seed >> 8) & 0xFFFFu) / 65535.0f;
        };
        for (int i = 0; i < kEmberCount; ++i) {
            embers[i].x = 0.22f + next_unit() * 0.77f;
            embers[i].y = next_unit();
            embers[i].radius = 0.6f + next_unit() * 1.0f;
            embers[i].vx = (next_unit() - 0.4f) * 0.016f;
            embers[i].vy = 0.045f + embers[i].radius * 0.035f + next_unit() * 0.030f;
            embers[i].phase = next_unit() * 6.28318f;
            embers[i].alpha = 0.40f + next_unit() * 0.55f;
            embers[i].secondary = (i % 5) == 0;
        }
    }

    void StepEmbers(float dt) {
        for (int i = 0; i < kEmberCount; ++i) {
            Ember& e = embers[i];
            e.y -= e.vy * dt;
            e.x += (e.vx + 0.010f * std::sin(anim_time * 0.8f + e.phase)) * dt;
            if (e.y < -0.05f || e.x > 1.04f || e.x < -0.04f) {
                e.y = 1.02f;
                e.x = 0.20f + static_cast<float>((i * 41) % 76) * 0.01f;
            }
        }
    }

    void ReleaseBackbuffer() {
        if (back_dc) {
            if (back_old) SelectObject(back_dc, back_old);
            DeleteDC(back_dc);
            back_dc = nullptr;
            back_old = nullptr;
        }
        if (back_bitmap) {
            DeleteObject(back_bitmap);
            back_bitmap = nullptr;
        }
        back_w = 0;
        back_h = 0;
    }

    bool EnsureBackbuffer(HDC reference, int width, int height) {
        if (width <= 0 || height <= 0) return false;
        if (back_dc && back_w == width && back_h == height) return true;
        ReleaseBackbuffer();
        back_dc = CreateCompatibleDC(reference);
        if (!back_dc) return false;
        back_bitmap = CreateCompatibleBitmap(reference, width, height);
        if (!back_bitmap) {
            DeleteDC(back_dc);
            back_dc = nullptr;
            return false;
        }
        back_old = static_cast<HBITMAP>(SelectObject(back_dc, back_bitmap));
        back_w = width;
        back_h = height;
        return true;
    }

    void RebuildScaledBanner(int width_px, int hero_px) {
        if (!has_gdiplus || !source_banner || width_px <= 0 || hero_px <= 0) {
            scaled_banner.reset();
            cached_banner_w = 0;
            cached_banner_h = 0;
            return;
        }
        if (scaled_banner && cached_banner_w == width_px && cached_banner_h == hero_px &&
            cached_banner_theme == state.theme) {
            return;
        }
        auto surface = std::make_unique<Gdiplus::Bitmap>(width_px, hero_px, PixelFormat32bppRGB);
        if (!surface || surface->GetLastStatus() != Gdiplus::Ok) {
            scaled_banner.reset();
            return;
        }
        Gdiplus::Graphics g(surface.get());
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.Clear(Argb(255, colors.background));

        const float src_w = static_cast<float>(source_banner->GetWidth());
        const float src_h = static_cast<float>(source_banner->GetHeight());
        const float dst_w = static_cast<float>(width_px);
        const float dst_h = static_cast<float>(hero_px);
        const float scale = max(dst_w / src_w, dst_h / src_h);
        const float draw_w = src_w * scale;
        const float draw_h = src_h * scale;
        const float draw_x = dst_w - draw_w;
        const float draw_y = (dst_h - draw_h) * 0.5f;
        g.DrawImage(source_banner.get(), draw_x, draw_y, draw_w, draw_h);

        // Gritty dark industrial vignette keeps left title crisp while preserving architecture on the right.
        Gdiplus::LinearGradientBrush left_scrim(
            Gdiplus::PointF(0.0f, 0.0f),
            Gdiplus::PointF(dst_w + 2.0f, 0.0f),
            Argb(245, colors.background),
            Argb(0, colors.background));
        const Gdiplus::Color stops[4] = {
            Argb(245, colors.background),
            Argb(205, colors.background),
            Argb(42, colors.background),
            Argb(12, colors.background)
        };
        const Gdiplus::REAL pos[4] = {0.0f, 0.38f, 0.74f, 1.0f};
        left_scrim.SetInterpolationColors(stops, pos, 4);
        g.FillRectangle(&left_scrim, 0.0f, 0.0f, dst_w, dst_h);

        Gdiplus::LinearGradientBrush bottom_scrim(
            Gdiplus::PointF(0.0f, dst_h * 0.44f),
            Gdiplus::PointF(0.0f, dst_h + 2.0f),
            Argb(0, colors.background),
            Argb(255, colors.background));
        const Gdiplus::Color bstops[4] = {
            Argb(0, colors.background),
            Argb(168, colors.background),
            Argb(255, colors.background),
            Argb(255, colors.background)
        };
        const Gdiplus::REAL bpos[4] = {0.0f, 0.58f, 0.88f, 1.0f};
        bottom_scrim.SetInterpolationColors(bstops, bpos, 4);
        g.FillRectangle(&bottom_scrim, 0.0f, dst_h * 0.44f, dst_w, dst_h * 0.58f);

        scaled_banner = std::move(surface);
        cached_banner_w = width_px;
        cached_banner_h = hero_px;
        cached_banner_theme = state.theme;
    }

    static int ButtonSlotFromId(int id) {
        switch (id) {
        case kBrowse: return kBtnBrowse;
        case kApply: return kBtnApply;
        case kJoinButton: return kBtnJoin;
        case kPrimary: return kBtnPrimary;
        case kReinstall: return kBtnReinstall;
        case kRemove: return kBtnRemove;
        case kKofi: return kBtnKofi;
        case kDiscord: return kBtnDiscord;
        case kWebsite: return kBtnWebsite;
        case kFsPatreon: return kBtnFsPatreon;
        case kFsDiscord: return kBtnFsDiscord;
        default: return -1;
        }
    }

    HWND ButtonHandle(int slot) const {
        switch (slot) {
        case kBtnBrowse: return browse;
        case kBtnApply: return apply;
        case kBtnJoin: return join_button;
        case kBtnPrimary: return primary;
        case kBtnReinstall: return reinstall;
        case kBtnRemove: return remove;
        case kBtnKofi: return kofi;
        case kBtnDiscord: return discord;
        case kBtnWebsite: return website;
        case kBtnFsPatreon: return fs_patreon;
        case kBtnFsDiscord: return fs_discord;
        default: return nullptr;
        }
    }

    HWND Control(const wchar_t* type, const wchar_t* text, DWORD style, int id = 0) const {
        return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                               window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                               instance, nullptr);
    }

    bool CreateControls() {
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
        InitCommonControlsEx(&icc);
        constexpr DWORD kButtonStyle = BS_OWNERDRAW | WS_TABSTOP;
        language = Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                           WS_TABSTOP | WS_VSCROLL, kLanguage);
        folder = Control(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, kFolder);
        browse = Control(L"BUTTON", L"", kButtonStyle, kBrowse);
        apply = Control(L"BUTTON", L"", kButtonStyle, kApply);
        join_input = Control(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, kJoinInput);
        join_button = Control(L"BUTTON", L"", kButtonStyle, kJoinButton);
        primary = Control(L"BUTTON", L"", kButtonStyle, kPrimary);
        reinstall = Control(L"BUTTON", L"", kButtonStyle, kReinstall);
        remove_settings = Control(L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, kRemoveSettings);
        remove = Control(L"BUTTON", L"", kButtonStyle, kRemove);
        kofi = Control(L"BUTTON", L"", kButtonStyle, kKofi);
        discord = Control(L"BUTTON", L"", kButtonStyle, kDiscord);
        website = Control(L"BUTTON", L"", kButtonStyle, kWebsite);
        fs_patreon = Control(L"BUTTON", L"", kButtonStyle, kFsPatreon);
        fs_discord = Control(L"BUTTON", L"", kButtonStyle, kFsDiscord);
        if (!language || !folder || !browse || !apply || !join_input || !join_button ||
            !primary || !reinstall || !remove_settings || !remove ||
            !kofi || !discord || !website || !fs_patreon || !fs_discord) return false;

        if (!SetWindowSubclass(remove_settings, SettingsCheckboxProc, 1u, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        if (!SetWindowSubclass(language, LanguageComboProc, 10u, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        if (!SetWindowSubclass(join_input, JoinInputProc, 11u, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        const HWND buttons[kBtnCount] = {
            browse, apply, join_button, primary, reinstall, remove,
            kofi, discord, website, fs_patreon, fs_discord
        };
        for (int i = 0; i < kBtnCount; ++i) {
            if (!SetWindowSubclass(buttons[i], TrackedButtonProc, 20u + static_cast<UINT_PTR>(i),
                                   reinterpret_cast<DWORD_PTR>(this)))
                return false;
        }

        ApplyControlTheme(language, HighContrast() ? L"" : L"DarkMode_CFD");

        body_font = CreateFontW(-Scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        bold_font = CreateFontW(-Scale(13), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        button_font = CreateFontW(-Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        button_bold_font = CreateFontW(-Scale(15), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        link_font = CreateFontW(-Scale(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        badge_font = CreateFontW(-Scale(11), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        subtitle_font = CreateFontW(-Scale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        title_font = CreateFontW(-Scale(25), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");

        const HWND controls[]{language, folder, browse, apply, join_input, join_button,
                              primary, reinstall, remove_settings, remove,
                              kofi, discord, website, fs_patreon, fs_discord};
        for (HWND control : controls) {
            HFONT font = body_font ? body_font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        }

        tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                  WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                  window, nullptr, instance, nullptr);
        if (tooltip) {
            SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, Scale(420));
            auto add_tip = [this](HWND target, const wchar_t* url) {
                TOOLINFOW ti{};
#ifdef TTTOOLINFOW_V1_SIZE
                ti.cbSize = TTTOOLINFOW_V1_SIZE;
#else
                ti.cbSize = sizeof(ti);
#endif
                ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                ti.hwnd = window;
                ti.uId = reinterpret_cast<UINT_PTR>(target);
                ti.lpszText = const_cast<wchar_t*>(url);
                SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
            };
            add_tip(kofi, kKofiUrl);
            add_tip(discord, kDiscordUrl);
            add_tip(website, kWebsiteUrl);
            add_tip(fs_patreon, kFsPatreonUrl);
            add_tip(fs_discord, kFsDiscordUrl);
        }

        large_icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                   Scale(32), Scale(32), LR_DEFAULTCOLOR));
        small_icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                   Scale(16), Scale(16), LR_DEFAULTCOLOR));
        emblem_icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                    Scale(64), Scale(64), LR_DEFAULTCOLOR));
        if (large_icon) SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large_icon));
        if (small_icon) SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_icon));

        for (size_t i = 0; i < kLanguageCount; ++i) {
            if (SendMessageW(language, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(kWindowText[i].language_name)) < 0) return false;
        }
        SendMessageW(language, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), Scale(27));
        SendMessageW(folder, EM_SETLIMITTEXT, 32767, 0);
        SendMessageW(join_input, EM_SETLIMITTEXT, 256, 0);
        SetWindowTextW(folder, state.game_directory.c_str());
        if (!state.join_input_text.empty()) {
            SetWindowTextW(join_input, state.join_input_text.c_str());
        }
        join_was_empty = GetWindowTextLengthW(join_input) == 0;
        UpdateControls();
        Layout();
        SyncAnimationTimer();
        return true;
    }

    void SyncAnimationTimer() {
        const bool should_run = !HighContrast() && !IsIconic(window);
        if (should_run == anim_timer_running) return;
        if (should_run) SetTimer(window, kAnimationTimer, kAnimationFrameMs, nullptr);
        else KillTimer(window, kAnimationTimer);
        anim_timer_running = should_run;
    }

    int MeasureLinkButtonWidth(HWND btn, HFONT font, int min_logical_w) const {
        if (!btn) return min_logical_w;
        wchar_t label[64]{};
        const int len = GetWindowTextW(btn, label, ARRAYSIZE(label));
        if (len <= 0) return min_logical_w;
        int text_logical_w = 0;
        if (HDC dc = GetDC(window)) {
            HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
            SIZE sz{};
            if (GetTextExtentPoint32W(dc, label, len, &sz)) {
                text_logical_w = MulDiv(sz.cx, 96, dpi);
            }
            if (old) SelectObject(dc, old);
            ReleaseDC(window, dc);
        }
        return max(min_logical_w, min(224, text_logical_w + 44));
    }

    void Layout() {
        const RECT area = ClientArea();
        const int width = area.right;
        const int height = area.bottom;
        const int action_top = height - 126;
        const int remove_w = 204;
        const int remove_left = width - 28 - remove_w;
        const int link_top = height - 41;
        const int link_h = 30;
        auto move = [this](HWND control, int left, int top, int control_width, int control_height) {
            MoveWindow(control, Scale(left), Scale(top), Scale(control_width), Scale(control_height), TRUE);
        };
        move(language, width - 194, 44, 166, 240);
        move(folder, 52, 247, width - 340, 20);
        move(browse, width - 272, 238, 110, 38);
        move(apply, width - 154, 238, 112, 38);
        move(join_input, 52, kJoinPanelTop + 43, width - 222, 20);
        move(join_button, width - 154, kJoinPanelTop + 34, 112, 38);
        move(primary, 28, action_top, 162, 42);
        move(reinstall, 202, action_top, 168, 42);
        move(remove, remove_left, action_top, remove_w, 42);
        move(remove_settings, remove_left, height - 78, remove_w, 22);

        int link_gap = 8;
        int kofi_w = MeasureLinkButtonWidth(kofi, bold_font, 132);
        int discord_w = MeasureLinkButtonWidth(discord, link_font, 88);
        int web_w = MeasureLinkButtonWidth(website, link_font, 88);
        const bool show_fs = state.theme == LauncherTheme::FinalStand;
        ShowWindow(fs_patreon, show_fs ? SW_SHOW : SW_HIDE);
        ShowWindow(fs_discord, show_fs ? SW_SHOW : SW_HIDE);
        EnableWindow(fs_patreon, show_fs ? TRUE : FALSE);
        EnableWindow(fs_discord, show_fs ? TRUE : FALSE);
        if (show_fs) {
            int patreon_w = MeasureLinkButtonWidth(fs_patreon, link_font, 104);
            int fs_discord_w = MeasureLinkButtonWidth(fs_discord, link_font, 104);
            const int avail = max(1, width - 56);
            int sum = kofi_w + discord_w + web_w + patreon_w + fs_discord_w + 4 * link_gap;
            if (sum > avail) {
                link_gap = 6;
                sum = kofi_w + discord_w + web_w + patreon_w + fs_discord_w + 4 * link_gap;
            }
            if (sum > avail) {
                const int target_sum = max(300, avail - 4 * link_gap);
                const int raw_sum = max(1, kofi_w + discord_w + web_w + patreon_w + fs_discord_w);
                kofi_w = max(60, MulDiv(kofi_w, target_sum, raw_sum));
                discord_w = max(60, MulDiv(discord_w, target_sum, raw_sum));
                web_w = max(60, MulDiv(web_w, target_sum, raw_sum));
                patreon_w = max(60, MulDiv(patreon_w, target_sum, raw_sum));
                fs_discord_w = max(60, target_sum - (kofi_w + discord_w + web_w + patreon_w));
            }
            move(kofi, 28, link_top, kofi_w, link_h);
            move(discord, 28 + kofi_w + link_gap, link_top, discord_w, link_h);
            move(website, 28 + kofi_w + link_gap + discord_w + link_gap, link_top, web_w, link_h);
            const int fs_discord_left = width - 28 - fs_discord_w;
            move(fs_discord, fs_discord_left, link_top, fs_discord_w, link_h);
            move(fs_patreon, fs_discord_left - link_gap - patreon_w, link_top, patreon_w, link_h);
        } else {
            move(kofi, 28, link_top, kofi_w, link_h);
            move(discord, 28 + kofi_w + link_gap, link_top, discord_w, link_h);
            move(website, 28 + kofi_w + link_gap + discord_w + link_gap, link_top, web_w, link_h);
        }

        RECT client_px{};
        GetClientRect(window, &client_px);
        RebuildScaledBanner(client_px.right, Scale(kHeroHeight));
        InvalidateRect(window, nullptr, FALSE);
    }

    const WindowText& Captions() const { return kWindowText[LanguageIndex(state.language)]; }

    std::wstring FolderText() const {
        const int length = GetWindowTextLengthW(folder);
        if (!length) return {};
        std::wstring text(static_cast<size_t>(length) + 1, L'\0');
        text.resize(GetWindowTextW(folder, &text[0], length + 1));
        return text;
    }

    std::wstring JoinInputText() const {
        if (!join_input) return {};
        const int length = GetWindowTextLengthW(join_input);
        if (!length) return {};
        std::wstring text(static_cast<size_t>(length) + 1, L'\0');
        text.resize(GetWindowTextW(join_input, &text[0], length + 1));
        return text;
    }

    bool JoinInputHasNonSpace() const {
        const std::wstring text = JoinInputText();
        return text.find_first_not_of(L" \t\r\n") != std::wstring::npos;
    }

    void UpdateAvailability() {
        edited_folder = FolderText() != state.game_directory;
        const bool can_act = !state.busy && !edited_folder;
        EnableWindow(language, !state.busy);
        EnableWindow(folder, !state.busy && state.can_browse);
        EnableWindow(browse, !state.busy && state.can_browse);
        EnableWindow(apply, !state.busy && state.can_browse && edited_folder);
        EnableWindow(join_input, !state.busy);
        EnableWindow(join_button, can_act && JoinInputHasNonSpace());
        EnableWindow(primary, (state.busy && state.can_cancel) || (can_act && state.can_use_primary));
        EnableWindow(reinstall, can_act && state.can_reinstall);
        EnableWindow(remove, can_act && state.can_remove);
        EnableWindow(remove_settings, can_act && state.can_remove);
        EnableWindow(kofi, TRUE);
        EnableWindow(discord, TRUE);
        EnableWindow(website, TRUE);
        const bool show_fs = state.theme == LauncherTheme::FinalStand;
        EnableWindow(fs_patreon, show_fs ? TRUE : FALSE);
        EnableWindow(fs_discord, show_fs ? TRUE : FALSE);
        InvalidateRect(window, nullptr, FALSE);
    }

    void UpdateControls() {
        const WindowText& text = Captions();
        SetWindowTextW(browse, text.browse);
        SetWindowTextW(apply, text.apply);
        SetWindowTextW(join_button, text.join_button);
        if (join_input) InvalidateRect(join_input, nullptr, TRUE);
        if (state.busy && state.can_cancel) {
            SetWindowTextW(primary, text.cancel);
        } else {
            switch (state.primary_action) {
                case LauncherPrimaryAction::Install: SetWindowTextW(primary, text.install); break;
                case LauncherPrimaryAction::Update: SetWindowTextW(primary, text.update); break;
                case LauncherPrimaryAction::Play: SetWindowTextW(primary, text.play); break;
            }
        }
        SetWindowTextW(reinstall, text.reinstall);
        SetWindowTextW(remove, text.remove);
        SetWindowTextW(remove_settings, text.remove_settings);
        SetWindowTextW(kofi, text.kofi_button);
        SetWindowTextW(discord, text.discord_button);
        SetWindowTextW(website, text.website_button);
        SetWindowTextW(fs_patreon, text.fs_patreon_button);
        SetWindowTextW(fs_discord, text.fs_discord_button);
        const size_t language_index = LanguageIndex(state.language);
        if (SendMessageW(language, CB_GETCURSEL, 0, 0) != static_cast<LRESULT>(language_index)) {
            SendMessageW(language, CB_SETCURSEL, language_index, 0);
        }
        RECT rc{};
        if (window && GetClientRect(window, &rc) && rc.right > 0) {
            Layout();
        }
        UpdateAvailability();
    }

    void SetState(LauncherViewState next) {
        const bool directory_changed = state.game_directory != next.game_directory;
        const bool theme_changed = state.theme != next.theme;
        const bool folder_result = applying_folder && !next.busy;
        const bool focus_apply = GetFocus() == apply;
        const bool should_sync_join = next.sync_join_input;
        const bool should_auto_join = next.auto_trigger_join;
        if (state.waiting_for_game_exit != next.waiting_for_game_exit) {
            if (next.waiting_for_game_exit) SetTimer(window, kGameSessionTimer, kGameSessionPollMs, nullptr);
            else KillTimer(window, kGameSessionTimer);
        }
        state = std::move(next);
        state.sync_join_input = false;
        state.auto_trigger_join = false;
        auto_join.Arm(should_auto_join);
        if (theme_changed) {
            colors = WindowPalette(state.theme);
            InitEmbers();
            Layout();
        }
        if (directory_changed || (!state.busy && !state.can_remove)) {
            SendMessageW(remove_settings, BM_SETCHECK, BST_UNCHECKED, 0);
        }
        if (folder_result) applying_folder = false;
        if ((directory_changed || folder_result) && FolderText() != state.game_directory) {
            SetWindowTextW(folder, state.game_directory.c_str());
        }
        if (should_sync_join && JoinInputText() != state.join_input_text) {
            SetWindowTextW(join_input, state.join_input_text.c_str());
        }
        UpdateControls();
        if (focus_apply && !IsWindowEnabled(apply) && IsWindowEnabled(folder)) SetFocus(folder);
        if (!state.busy && (auto_join.IsPending() || !queued_copydata_uri.empty())) {
            PostMessageW(window, kAutoJoinTrigger, 0, 0);
        }
        if (deferred_remote_check && !state.busy && !handling_request && !picking_folder && !confirming_remove) {
            deferred_remote_check = false;
            PostMessageW(window, kRemoteUpdateCheckDoneMsg, 0, 0);
        }
        if (deferred_ready_to_swap && !handling_request && !picking_folder && !confirming_remove) {
            deferred_ready_to_swap = false;
            PostMessageW(window, kRemoteUpdateReadyToSwap, 0, 0);
        }
    }

    bool PostReadyToSwap() {
        AcquireSRWLockExclusive(&state_lock);
        const bool accepted = state_target != nullptr &&
            PostMessageW(state_target, kRemoteUpdateReadyToSwap, 0, 0) != FALSE;
        ReleaseSRWLockExclusive(&state_lock);
        return accepted;
    }

    bool QueueState(LauncherViewState next) {
        AcquireSRWLockExclusive(&state_lock);
        const bool accepted = state_target &&
            (state_queued || PostMessageW(state_target, kApplyState, 0, 0));
        if (accepted) {
            queued_state = std::move(next);
            state_queued = true;
        }
        ReleaseSRWLockExclusive(&state_lock);
        return accepted;
    }

    void ReceiveState() {
        AcquireSRWLockExclusive(&state_lock);
        const bool pending = state_queued;
        LauncherViewState next = std::move(queued_state);
        state_queued = false;
        ReleaseSRWLockExclusive(&state_lock);
        if (pending) SetState(std::move(next));
    }

    COLORREF StatusColor() const {
        if (edited_folder && !state.busy) return colors.brass;
        if (state.status_kind == LauncherStatus::Ready) return colors.ready;
        if (state.status_kind == LauncherStatus::Warning) return colors.warning;
        if (state.status_kind == LauncherStatus::Error) return colors.error;
        return colors.text;
    }

    void DrawArmorPanel(Gdiplus::Graphics& g, float x, float y, float w, float h,
                        COLORREF frame_color, COLORREF edge_glow) const {
        const float cut = static_cast<float>(Scale(9));
        Gdiplus::GraphicsPath outer;
        AddChamferRectPath(outer, x, y, w, h, cut);

        if (HighContrast()) {
            Gdiplus::SolidBrush fill(Argb(255, colors.panel_top));
            g.FillPath(&fill, &outer);
            Gdiplus::Pen border_pen(Argb(255, frame_color), 1.0f);
            g.DrawPath(&border_pen, &outer);
            return;
        }

        Gdiplus::LinearGradientBrush fill(Gdiplus::PointF(x, y), Gdiplus::PointF(x, y + h + 2.0f),
                                          Argb(255, colors.panel_top), Argb(255, colors.panel_bottom));
        g.FillPath(&fill, &outer);

        // Subtle brushed industrial steel grain lines & edge patina clipped to armor silhouette.
        g.SetClip(&outer);
        const int step_y = max(3, Scale(4));
        Gdiplus::Pen scan_dark(Argb(20, RGB(0, 0, 0)), 1.0f);
        for (int sy = static_cast<int>(y) + 2; sy < static_cast<int>(y + h); sy += step_y) {
            g.DrawLine(&scan_dark, x, static_cast<float>(sy), x + w, static_cast<float>(sy));
        }
        Gdiplus::LinearGradientBrush patina(Gdiplus::PointF(x, y), Gdiplus::PointF(x + w + 2.0f, y),
                                            Argb(26, edge_glow), Argb(0, edge_glow));
        const Gdiplus::Color p_cols[3] = {Argb(26, edge_glow), Argb(0, edge_glow), Argb(0, edge_glow)};
        const Gdiplus::REAL p_pos[3] = {0.0f, 0.35f, 1.0f};
        patina.SetInterpolationColors(p_cols, p_pos, 3);
        g.FillPath(&patina, &outer);
        g.ResetClip();

        Gdiplus::Pen outer_pen(Argb(245, frame_color), max(1.2f, static_cast<float>(Scale(14)) * 0.1f));
        g.DrawPath(&outer_pen, &outer);

        // Recessed inner etched bevel frame matching Dawn of War II Retribution UI plates.
        const float ins = static_cast<float>(Scale(3));
        Gdiplus::GraphicsPath inner;
        AddChamferRectPath(inner, x + ins, y + ins, w - ins * 2.0f, h - ins * 2.0f, max(2.0f, cut - ins * 0.6f));
        Gdiplus::Pen inner_pen(Argb(190, colors.inner_bevel), 1.0f);
        g.DrawPath(&inner_pen, &inner);

        // Subtle top metallic lip highlight and riveted steel corner studs.
        Gdiplus::Pen lip(Argb(45, RGB(255, 255, 255)), 1.0f);
        g.DrawLine(&lip, x + cut + 1.0f, y + 1.0f, x + w - cut - 1.0f, y + 1.0f);

        const float roff = static_cast<float>(Scale(7));
        const float rdia = static_cast<float>(Scale(3));
        Gdiplus::SolidBrush rivet(Argb(150, frame_color));
        g.FillRectangle(&rivet, x + roff, y + roff, rdia, rdia);
        g.FillRectangle(&rivet, x + w - roff - rdia, y + roff, rdia, rdia);
        g.FillRectangle(&rivet, x + roff, y + h - roff - rdia, rdia, rdia);
        g.FillRectangle(&rivet, x + w - roff - rdia, y + h - roff - rdia, rdia, rdia);
    }

    void PaintScene(HDC dc, int width_px, int height_px, const RECT& area) {
        const bool hc = HighContrast();
        RECT full_px{0, 0, width_px, height_px};
        FillRect(dc, &full_px, Brush(dc, colors.background));

        const int hero_px = Scale(kHeroHeight);
        if (!hc && has_gdiplus) {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

            if (scaled_banner) {
                g.DrawImage(scaled_banner.get(), 0, 0, width_px, hero_px);
            } else {
                Gdiplus::LinearGradientBrush hero_grad(
                    Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(static_cast<float>(width_px), static_cast<float>(hero_px + 2)),
                    Argb(255, colors.panel_top), Argb(255, colors.background));
                g.FillRectangle(&hero_grad, 0, 0, width_px, hero_px);
            }

            g.SetClip(Gdiplus::Rect(0, 0, width_px, max(1, hero_px - 3)));
            for (const Ember& e : embers) {
                const float ex = e.x * static_cast<float>(width_px);
                const float ey = e.y * static_cast<float>(hero_px);
                const float r = e.radius * dpi / 96.0f;
                const float fade = max(0.0f, min(1.0f, min(e.y * 5.0f, (1.0f - e.y) * 8.0f)));
                const float shimmer = 0.82f + 0.18f * std::sin(anim_time * 1.7f + e.phase);
                const BYTE alpha = static_cast<BYTE>(215.0f * e.alpha * fade * shimmer);
                const COLORREF color = e.secondary ? colors.spark_tail : colors.spark_core;
                Gdiplus::SolidBrush glow(Argb(alpha / 6, color));
                Gdiplus::SolidBrush core(Argb(alpha, color));
                g.FillEllipse(&glow, ex - 2.4f * r, ey - 2.4f * r, 4.8f * r, 4.8f * r);
                g.FillEllipse(&core, ex - r, ey - r, 2.0f * r, 2.0f * r);
            }
            g.ResetClip();

            // Corner tactical viewport brackets around hero header.
            const float bk = static_cast<float>(Scale(12));
            const float m = static_cast<float>(Scale(10));
            Gdiplus::Pen brk_pen(Argb(145, colors.border), 1.5f);
            g.DrawLine(&brk_pen, m, m + bk, m, m);
            g.DrawLine(&brk_pen, m, m, m + bk, m);
            g.DrawLine(&brk_pen, static_cast<float>(width_px) - m - bk, static_cast<float>(hero_px) - m,
                       static_cast<float>(width_px) - m, static_cast<float>(hero_px) - m);
            g.DrawLine(&brk_pen, static_cast<float>(width_px) - m, static_cast<float>(hero_px) - m,
                       static_cast<float>(width_px) - m, static_cast<float>(hero_px) - m - bk);

            // Chamfered engraved variant plaque above title.
            const wchar_t* badge_text = state.theme == LauncherTheme::FinalStand
                ? L"FINAL STAND  //  LSSFS" : L"RETRIBUTION  //  LSS";
            const int pill_x = Scale(102);
            const int pill_y = Scale(34);
            const int pill_w = Scale(state.theme == LauncherTheme::FinalStand ? 168 : 156);
            const int pill_h = Scale(22);
            Gdiplus::GraphicsPath plaque;
            AddChamferRectPath(plaque, static_cast<float>(pill_x), static_cast<float>(pill_y),
                               static_cast<float>(pill_w), static_cast<float>(pill_h), static_cast<float>(Scale(4)));
            Gdiplus::SolidBrush plaque_fill(Argb(230, colors.field));
            g.FillPath(&plaque_fill, &plaque);
            Gdiplus::Pen plaque_edge(Argb(215, colors.brass), 1.0f);
            g.DrawPath(&plaque_edge, &plaque);

            // Heavy double-iron horizontal frame rail with chamfered central Imperial clasp.
            const float line_y = static_cast<float>(hero_px - 2);
            Gdiplus::Pen backing_pen(Argb(255, colors.inner_bevel), max(2.0f, static_cast<float>(Scale(3))));
            g.DrawLine(&backing_pen, static_cast<float>(Scale(24)), line_y,
                       static_cast<float>(width_px - Scale(24)), line_y);
            Gdiplus::LinearGradientBrush rule_brush(
                Gdiplus::PointF(static_cast<float>(Scale(24)), line_y),
                Gdiplus::PointF(static_cast<float>(width_px - Scale(22)), line_y),
                Argb(235, colors.brass), Argb(120, colors.sec_edge));
            Gdiplus::Pen rule_pen(&rule_brush, max(1.0f, static_cast<float>(Scale(12)) * 0.1f));
            g.DrawLine(&rule_pen, static_cast<float>(Scale(24)), line_y,
                       static_cast<float>(width_px - Scale(24)), line_y);
            const float cx = static_cast<float>(width_px) * 0.5f;
            const float dw = static_cast<float>(Scale(10));
            const float dh = static_cast<float>(Scale(4));
            const Gdiplus::PointF clasp[4] = {{cx, line_y - dh}, {cx + dw, line_y}, {cx, line_y + dh}, {cx - dw, line_y}};
            Gdiplus::SolidBrush clasp_fill(Argb(255, colors.brass));
            g.FillPolygon(&clasp_fill, clasp, 4);

            // Folder armor panel & chamfered recessed path field well.
            DrawArmorPanel(g, static_cast<float>(Scale(28)), static_cast<float>(Scale(200)),
                           static_cast<float>(width_px - Scale(56)), static_cast<float>(Scale(92)),
                           colors.border, colors.sec_edge);

            Gdiplus::GraphicsPath edit_well;
            const float well_x = static_cast<float>(Scale(44));
            const float well_y = static_cast<float>(Scale(238));
            const float well_w = static_cast<float>(width_px - Scale(324));
            const float well_h = static_cast<float>(Scale(38));
            AddChamferRectPath(edit_well, well_x, well_y, well_w, well_h, static_cast<float>(Scale(5)));
            Gdiplus::SolidBrush edit_fill(Argb(255, colors.field));
            g.FillPath(&edit_fill, &edit_well);
            const COLORREF well_rim = GetFocus() == folder ? colors.sec_edge_hot : colors.border;
            Gdiplus::Pen edit_border(Argb(255, well_rim), GetFocus() == folder ? 1.5f : 1.0f);
            g.DrawPath(&edit_border, &edit_well);

            // Join lobby armor panel & chamfered recessed invite input well.
            DrawArmorPanel(g, static_cast<float>(Scale(28)), static_cast<float>(Scale(kJoinPanelTop)),
                           static_cast<float>(width_px - Scale(56)), static_cast<float>(Scale(kJoinPanelHeight)),
                           colors.border, colors.sec_edge);

            Gdiplus::GraphicsPath join_well;
            const float jwell_x = static_cast<float>(Scale(44));
            const float jwell_y = static_cast<float>(Scale(kJoinPanelTop + 34));
            const float jwell_w = static_cast<float>(width_px - Scale(206));
            const float jwell_h = static_cast<float>(Scale(38));
            AddChamferRectPath(join_well, jwell_x, jwell_y, jwell_w, jwell_h, static_cast<float>(Scale(5)));
            Gdiplus::SolidBrush join_fill(Argb(255, colors.field));
            g.FillPath(&join_fill, &join_well);
            const COLORREF jwell_rim = GetFocus() == join_input ? colors.sec_edge_hot : colors.border;
            Gdiplus::Pen join_border(Argb(255, jwell_rim), GetFocus() == join_input ? 1.5f : 1.0f);
            g.DrawPath(&join_border, &join_well);

            // Status cogitator panel with chamfered left gauge rail & pulsing diamond reticle.
            const COLORREF st_color = StatusColor();
            const float st_x = static_cast<float>(Scale(28));
            const float st_y = static_cast<float>(Scale(kStatusPanelTop));
            const float st_w = static_cast<float>(width_px - Scale(56));
            const float st_h = static_cast<float>(Scale(area.bottom - 142) - Scale(kStatusPanelTop));
            const COLORREF st_border = (state.status_kind == LauncherStatus::Warning ||
                                        state.status_kind == LauncherStatus::Error)
                ? BlendRgb(colors.border, st_color, 0.58f) : colors.border;
            DrawArmorPanel(g, st_x, st_y, st_w, st_h, st_border, st_color);

            // Machined vertical status gauge bar inside left inset bevel.
            const float rail_x = st_x + static_cast<float>(Scale(7));
            const float rail_y = st_y + static_cast<float>(Scale(10));
            const float rail_w = static_cast<float>(Scale(4));
            const float rail_h = max(8.0f, st_h - static_cast<float>(Scale(20)));
            Gdiplus::SolidBrush rail_brush(Argb(230, st_color));
            g.FillRectangle(&rail_brush, rail_x, rail_y, rail_w, rail_h);

            // Chamfered pulsing status diamond (or amber warning chevron) beside readout.
            const float bx = static_cast<float>(Scale(56));
            const float by = static_cast<float>(Scale(kStatusPanelTop + 30));
            const float pulse = 0.5f + 0.5f * std::sin(anim_time * 3.2f);
            const float r_core = static_cast<float>(Scale(5));
            const float r_halo = r_core + static_cast<float>(Scale(3)) + pulse * static_cast<float>(Scale(2));
            Gdiplus::Pen halo_pen(Argb(static_cast<BYTE>(65 + pulse * 85.0f), st_color), 1.2f);
            Gdiplus::SolidBrush core_fill(Argb(255, st_color));
            if (state.status_kind == LauncherStatus::Warning) {
                const Gdiplus::PointF w_outer[3] = {{bx, by - r_halo}, {bx + r_halo, by + r_halo * 0.75f}, {bx - r_halo, by + r_halo * 0.75f}};
                g.DrawPolygon(&halo_pen, w_outer, 3);
                const Gdiplus::PointF w_inner[3] = {{bx, by - r_core}, {bx + r_core, by + r_core * 0.75f}, {bx - r_core, by + r_core * 0.75f}};
                g.FillPolygon(&core_fill, w_inner, 3);
            } else {
                const Gdiplus::PointF d_outer[4] = {{bx, by - r_halo}, {bx + r_halo, by}, {bx, by + r_halo}, {bx - r_halo, by}};
                g.DrawPolygon(&halo_pen, d_outer, 4);
                const Gdiplus::PointF d_inner[4] = {{bx, by - r_core}, {bx + r_core, by}, {bx, by + r_core}, {bx - r_core, by}};
                g.FillPolygon(&core_fill, d_inner, 4);
            }

            // Progress bar (determinate during downloads, cogitator scanline otherwise).
            if (state.busy || state.waiting_for_game_exit) {
                const bool determinate = state.busy && state.has_progress;
                const float track_x = st_x + static_cast<float>(Scale(16));
                const float track_h = static_cast<float>(Scale(determinate ? 5 : 3));
                const float track_y = st_y + st_h - static_cast<float>(Scale(determinate ? 12 : 11));
                const float track_w = st_w - static_cast<float>(Scale(32));
                Gdiplus::SolidBrush track(Argb(210, colors.field));
                g.FillRectangle(&track, track_x, track_y, track_w, track_h);
                if (determinate) {
                    Gdiplus::Pen track_border(Argb(170, colors.inner_bevel), 1.0f);
                    g.DrawRectangle(&track_border, track_x, track_y, track_w, track_h);
                    const float clamped = max(0.0f, min(1.0f, state.progress_fraction));
                    const float fill_w = track_w * clamped;
                    if (fill_w > 0.5f) {
                        Gdiplus::LinearGradientBrush fill_brush(
                            Gdiplus::PointF(track_x, track_y),
                            Gdiplus::PointF(track_x + fill_w + 1.0f, track_y),
                            Argb(235, colors.cta_edge), Argb(255, colors.cta_edge_hot));
                        g.FillRectangle(&fill_brush, track_x, track_y, fill_w, track_h);
                    }
                } else {
                    const float cycle = std::fmod(anim_time * 0.75f, 1.35f) - 0.35f;
                    const float seg_w = track_w * 0.30f;
                    const float sx = max(track_x, track_x + cycle * track_w);
                    const float ex = min(track_x + track_w, track_x + cycle * track_w + seg_w);
                    if (ex > sx) {
                        Gdiplus::LinearGradientBrush glow(
                            Gdiplus::PointF(sx, track_y), Gdiplus::PointF(ex + 1.0f, track_y),
                            Argb(70, colors.cta_edge), Argb(255, colors.cta_edge_hot));
                        g.FillRectangle(&glow, sx, track_y, ex - sx, track_h);
                    }
                }
            }

            // Direct GDI typography rendered over backbuffer (zero opaque STATIC child seams).
            const int saved = SaveDC(dc);
            SetBkMode(dc, TRANSPARENT);

            if (emblem_icon) {
                DrawIconEx(dc, Scale(28), Scale(35), emblem_icon, Scale(64), Scale(64), 0, nullptr, DI_NORMAL);
            }

            if (badge_font) SelectObject(dc, badge_font);
            SetTextColor(dc, colors.brass);
            RECT pill_rc{pill_x, pill_y, pill_x + pill_w, pill_y + pill_h};
            DrawTextW(dc, badge_text, -1, &pill_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if (title_font) SelectObject(dc, title_font);
            RECT title_shadow = Pixels(102, 62, area.right - 208, 105);
            SetTextColor(dc, RGB(0, 0, 0));
            DrawTextW(dc, product_title, -1, &title_shadow, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            RECT title_rc = Pixels(102, 60, area.right - 208, 103);
            SetTextColor(dc, colors.text);
            DrawTextW(dc, product_title, -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if (subtitle_font) SelectObject(dc, subtitle_font);
            SetTextColor(dc, colors.subdued);
            const wchar_t* tag = state.theme == LauncherTheme::FinalStand
                ? L"WARHAMMER 40,000: DAWN OF WAR II  //  FINAL STAND EDITION"
                : L"WARHAMMER 40,000: DAWN OF WAR II  //  RETRIBUTION EDITION";
            RECT tag_rc = Pixels(102, 105, area.right - 208, 127);
            DrawTextW(dc, tag, -1, &tag_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (!state.version_line.empty()) {
                RECT version_rc = Pixels(102, 132, area.right - 40, 156);
                DrawTextW(dc, state.version_line.c_str(), -1, &version_rc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            const WindowText& cap = Captions();
            RECT lang_shadow = Pixels(area.right - 193, 23, area.right - 27, 43);
            SetTextColor(dc, RGB(0, 0, 0));
            DrawTextW(dc, cap.language, -1, &lang_shadow, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SetTextColor(dc, colors.text);
            RECT lang_rc = Pixels(area.right - 194, 22, area.right - 28, 42);
            DrawTextW(dc, cap.language, -1, &lang_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if (bold_font) SelectObject(dc, bold_font);
            SetTextColor(dc, colors.header_text);
            RECT game_rc = Pixels(44, 210, area.right - 44, 232);
            DrawTextW(dc, cap.game_folder, -1, &game_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            RECT join_rc = Pixels(44, kJoinPanelTop + 8, area.right - 44, kJoinPanelTop + 29);
            DrawTextW(dc, cap.join_lobby, -1, &join_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if (body_font) SelectObject(dc, body_font);
            SetTextColor(dc, st_color);
            const wchar_t* msg = (edited_folder && !state.busy) ? cap.folder_pending : state.status.c_str();
            RECT msg_rc = Pixels(76, kStatusPanelTop + 19, area.right - 46, area.bottom - 156);
            DrawTextW(dc, msg, -1, &msg_rc, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

            if (subtitle_font) SelectObject(dc, subtitle_font);
            SetTextColor(dc, BlendRgb(colors.subdued, colors.background, 0.35f));
            const wchar_t* footer = state.theme == LauncherTheme::FinalStand
                ? L"LSSFS  //  LOCAL SOLO & AI COMPANIONS FOR FINAL STAND"
                : L"LSS  //  LOCAL SOLO & AI COMPANIONS FOR THE LAST STAND";
            RECT foot_rc = Pixels(30, area.bottom - 78, area.right - 246, area.bottom - 58);
            DrawTextW(dc, footer, -1, &foot_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if (saved) RestoreDC(dc, saved);

            const float div_y = static_cast<float>(Scale(area.bottom - 51));
            Gdiplus::Pen div_dark(Argb(190, colors.inner_bevel), 1.0f);
            g.DrawLine(&div_dark, static_cast<float>(Scale(28)), div_y + 1.0f,
                       static_cast<float>(width_px - Scale(28)), div_y + 1.0f);
            Gdiplus::LinearGradientBrush div_grad(
                Gdiplus::PointF(static_cast<float>(Scale(28)), div_y),
                Gdiplus::PointF(static_cast<float>(width_px - Scale(26)), div_y),
                Argb(135, colors.brass), Argb(80, colors.border));
            Gdiplus::Pen div_pen(&div_grad, 1.0f);
            g.DrawLine(&div_pen, static_cast<float>(Scale(28)), div_y,
                       static_cast<float>(width_px - Scale(28)), div_y);
        } else {
            // High-Contrast fallback without artwork or gradients.
            const RECT line = Pixels(28, kHeroHeight - 2, area.right - 28, kHeroHeight);
            FillRect(dc, &line, Brush(dc, colors.border));

            const RECT folder_panel = Pixels(28, 200, area.right - 28, 292);
            FillRect(dc, &folder_panel, Brush(dc, colors.panel_top));
            FrameRect(dc, &folder_panel, Brush(dc, colors.border));

            const RECT field = Pixels(44, 238, area.right - 280, 276);
            FillRect(dc, &field, Brush(dc, colors.field));
            FrameRect(dc, &field, Brush(dc, GetFocus() == folder ? colors.cta_edge : colors.border));

            const RECT join_panel = Pixels(28, kJoinPanelTop, area.right - 28, kJoinPanelTop + kJoinPanelHeight);
            FillRect(dc, &join_panel, Brush(dc, colors.panel_top));
            FrameRect(dc, &join_panel, Brush(dc, colors.border));

            const RECT join_field = Pixels(44, kJoinPanelTop + 34, area.right - 162, kJoinPanelTop + 72);
            FillRect(dc, &join_field, Brush(dc, colors.field));
            FrameRect(dc, &join_field, Brush(dc, GetFocus() == join_input ? colors.cta_edge : colors.border));

            const RECT status_panel = Pixels(28, kStatusPanelTop, area.right - 28, area.bottom - 142);
            FillRect(dc, &status_panel, Brush(dc, colors.panel_top));
            FrameRect(dc, &status_panel, Brush(dc, colors.border));

            const RECT link_line = Pixels(28, area.bottom - 51, area.right - 28, area.bottom - 50);
            FillRect(dc, &link_line, Brush(dc, colors.border));

            const int saved = SaveDC(dc);
            SetBkMode(dc, TRANSPARENT);
            if (title_font) SelectObject(dc, title_font);
            SetTextColor(dc, colors.text);
            RECT title_rc = Pixels(28, 42, area.right - 208, 102);
            DrawTextW(dc, product_title, -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (!state.version_line.empty()) {
                if (subtitle_font) SelectObject(dc, subtitle_font);
                SetTextColor(dc, colors.subdued);
                RECT version_rc = Pixels(28, 108, area.right - 208, 132);
                DrawTextW(dc, state.version_line.c_str(), -1, &version_rc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            const WindowText& cap = Captions();
            if (body_font) SelectObject(dc, body_font);
            SetTextColor(dc, colors.subdued);
            RECT lang_rc = Pixels(area.right - 194, 22, area.right - 28, 42);
            DrawTextW(dc, cap.language, -1, &lang_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            RECT game_rc = Pixels(44, 210, area.right - 44, 232);
            DrawTextW(dc, cap.game_folder, -1, &game_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            RECT join_rc = Pixels(44, kJoinPanelTop + 8, area.right - 44, kJoinPanelTop + 29);
            DrawTextW(dc, cap.join_lobby, -1, &join_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            SetTextColor(dc, StatusColor());
            const wchar_t* msg = (edited_folder && !state.busy) ? cap.folder_pending : state.status.c_str();
            RECT msg_rc = Pixels(48, kStatusPanelTop + 18, area.right - 46, area.bottom - 156);
            DrawTextW(dc, msg, -1, &msg_rc, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            if (state.busy || state.waiting_for_game_exit) {
                const RECT track = Pixels(44, area.bottom - 154, area.right - 44, area.bottom - 148);
                FillRect(dc, &track, Brush(dc, colors.field));
                FrameRect(dc, &track, Brush(dc, colors.border));
                if (state.busy && state.has_progress) {
                    const float clamped = max(0.0f, min(1.0f, state.progress_fraction));
                    const LONG fill_w = static_cast<LONG>(std::lround(static_cast<float>(track.right - track.left) * clamped));
                    if (fill_w > 0) {
                        RECT fill_rc{track.left, track.top, min(track.right, track.left + fill_w), track.bottom};
                        FillRect(dc, &fill_rc, Brush(dc, colors.cta_top));
                    }
                }
            }
            if (saved) RestoreDC(dc, saved);
        }
    }

    void Paint() {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const RECT area = ClientArea();
        if (EnsureBackbuffer(dc, client.right, client.bottom)) {
            PaintScene(back_dc, client.right, client.bottom, area);
            BitBlt(dc, paint.rcPaint.left, paint.rcPaint.top,
                   paint.rcPaint.right - paint.rcPaint.left,
                   paint.rcPaint.bottom - paint.rcPaint.top,
                   back_dc, paint.rcPaint.left, paint.rcPaint.top, SRCCOPY);
        } else {
            PaintScene(dc, client.right, client.bottom, area);
        }
        EndPaint(window, &paint);
    }

    void PaintButton(const DRAWITEMSTRUCT& item) const {
        const bool enabled = !(item.itemState & ODS_DISABLED);
        const bool is_cancel_primary = item.CtlID == kPrimary && state.busy && state.can_cancel;
        const bool is_primary = (item.CtlID == kPrimary && !is_cancel_primary) || item.CtlID == kApply;
        const bool is_danger = item.CtlID == kRemove || is_cancel_primary;
        const bool is_link = IsLinkButtonId(static_cast<int>(item.CtlID));
        const bool is_kofi = item.CtlID == kKofi;
        const bool is_discord = item.CtlID == kDiscord;
        const bool is_fs_patreon = item.CtlID == kFsPatreon;
        const bool is_fs_discord = item.CtlID == kFsDiscord;
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        const int slot = ButtonSlotFromId(static_cast<int>(item.CtlID));
        const float hover = (slot >= 0 && enabled && !HighContrast()) ? button_hover[slot] : 0.0f;

        RECT bounds = item.rcItem;
        const int w = bounds.right - bounds.left;
        const int h = bounds.bottom - bounds.top;

        COLORREF bg_top = BlendRgb(colors.sec_top, colors.sec_edge, hover * 0.22f);
        COLORREF bg_bot = BlendRgb(colors.sec_bottom, colors.sec_top, hover * 0.35f);
        COLORREF edge = enabled ? BlendRgb(colors.sec_edge, colors.sec_edge_hot, hover) : colors.inner_bevel;
        COLORREF fg = enabled ? colors.text : colors.subdued;
        COLORREF icon_color = BlendRgb(colors.sec_edge_hot, colors.text, 0.35f);
        COLORREF icon_eye_color = RGB(22, 26, 48);
        if (!enabled) {
            bg_top = colors.panel_top;
            bg_bot = colors.panel_bottom;
        } else if (is_primary) {
            bg_top = pressed ? colors.cta_bottom : BlendRgb(colors.cta_top, colors.cta_edge_hot, hover * 0.28f);
            bg_bot = pressed ? colors.cta_bottom : BlendRgb(colors.cta_bottom, colors.cta_top, hover * 0.45f);
            edge = pressed ? colors.cta_edge : BlendRgb(colors.cta_edge, colors.cta_edge_hot, hover);
            fg = colors.cta_text;
        } else if (is_danger) {
            bg_top = pressed ? colors.danger_bottom : BlendRgb(colors.danger_top, colors.danger_edge, hover * 0.25f);
            bg_bot = colors.danger_bottom;
            edge = BlendRgb(colors.border, colors.danger_edge, 0.38f + hover * 0.62f);
        } else if (is_kofi && !HighContrast()) {
            bg_top = pressed ? RGB(110, 21, 34) : BlendRgb(RGB(207, 61, 71), RGB(236, 92, 98), hover * 0.35f);
            bg_bot = pressed ? RGB(82, 15, 25) : BlendRgb(RGB(110, 21, 34), RGB(146, 36, 50), hover * 0.42f);
            edge = pressed ? RGB(235, 132, 96) : BlendRgb(RGB(255, 156, 115), RGB(255, 200, 170), hover);
            fg = RGB(255, 248, 244);
            icon_color = fg;
        } else if (is_fs_patreon && !HighContrast()) {
            bg_top = pressed ? RGB(31, 13, 11) : BlendRgb(RGB(66, 28, 22), RGB(114, 46, 34), hover);
            bg_bot = pressed ? RGB(22, 9, 8) : BlendRgb(RGB(31, 13, 11), RGB(54, 22, 17), hover);
            edge = pressed ? RGB(204, 108, 64) : BlendRgb(RGB(228, 126, 76), RGB(255, 166, 114), hover);
            fg = RGB(246, 234, 224);
            icon_color = RGB(255, 132, 90);
        } else if ((is_discord || is_fs_discord) && !HighContrast()) {
            bg_top = pressed ? RGB(17, 21, 40) : BlendRgb(RGB(35, 42, 74), RGB(56, 68, 122), hover);
            bg_bot = pressed ? RGB(12, 15, 30) : BlendRgb(RGB(17, 21, 40), RGB(28, 35, 66), hover);
            edge = pressed ? RGB(96, 114, 204) : BlendRgb(RGB(114, 134, 232), RGB(156, 172, 255), hover);
            fg = RGB(234, 238, 252);
            icon_color = RGB(172, 186, 255);
        } else if (pressed) {
            bg_top = colors.sec_bottom;
        }

        const int saved_dc = SaveDC(item.hDC);
        HDC draw_dc = item.hDC;
        HDC mem_dc = nullptr;
        HBITMAP mem_bmp = nullptr;
        HBITMAP old_bmp = nullptr;
        const bool use_gdiplus = !HighContrast() && has_gdiplus && w > 0 && h > 0;
        if (use_gdiplus) {
            mem_dc = CreateCompatibleDC(item.hDC);
            mem_bmp = mem_dc ? CreateCompatibleBitmap(item.hDC, w, h) : nullptr;
            if (mem_dc && mem_bmp) {
                old_bmp = static_cast<HBITMAP>(SelectObject(mem_dc, mem_bmp));
                draw_dc = mem_dc;
                RECT fill_rc{0, 0, w, h};
                FillRect(draw_dc, &fill_rc, Brush(draw_dc, item.CtlID == kBrowse || item.CtlID == kApply ||
                                                    item.CtlID == kJoinButton
                                                    ? colors.panel_bottom : colors.background));
            }
        }

        HFONT text_font = is_primary ? (button_bold_font ? button_bold_font : body_font)
                        : is_kofi ? (bold_font ? bold_font : body_font)
                        : is_link ? (link_font ? link_font : body_font)
                        : (button_font ? button_font : body_font);
        if (text_font) SelectObject(draw_dc, text_font);
        wchar_t text[64]{};
        const int text_len = GetWindowTextW(item.hwndItem, text, ARRAYSIZE(text));
        UINT format = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
        if (item.itemState & ODS_NOACCEL) format |= DT_HIDEPREFIX;
        RECT text_rc = (draw_dc == item.hDC) ? bounds : RECT{0, 0, w, h};
        const bool draw_icon = is_link && use_gdiplus && draw_dc != item.hDC;
        const int icon_px = Scale(14);
        const int icon_gap = Scale(6);
        int icon_x = 0;
        const int icon_y = (h - icon_px) / 2;
        if (draw_icon) {
            SIZE text_sz{};
            if (text_len > 0) GetTextExtentPoint32W(draw_dc, text, text_len, &text_sz);
            const int total_w = icon_px + (text_len > 0 ? icon_gap + text_sz.cx : 0);
            const int start_x = max(Scale(6), (w - total_w) / 2);
            icon_x = start_x;
            text_rc = RECT{start_x + icon_px + icon_gap, 0, w - Scale(6), h};
            format = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                ((item.itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0u);
        }

        if (use_gdiplus && draw_dc != item.hDC) {
            Gdiplus::Graphics g(draw_dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            const float fw = static_cast<float>(w) - 1.0f;
            const float fh = static_cast<float>(h) - 1.0f;
            const float cut = static_cast<float>(Scale(is_link ? 4 : 5));
            Gdiplus::GraphicsPath path;
            AddChamferRectPath(path, 0.5f, 0.5f, fw, fh, cut);
            Gdiplus::LinearGradientBrush fill(Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(0.0f, fh + 2.0f),
                                              Argb(255, bg_top), Argb(255, bg_bot));
            g.FillPath(&fill, &path);

            // DoW II signature inner glowing lower floor strip when button is enabled.
            if (enabled) {
                g.SetClip(&path);
                const float glow_h = static_cast<float>(Scale(is_link ? 8 : 9));
                const BYTE glow_alpha = static_cast<BYTE>(is_kofi ? (96.0f + hover * 56.0f)
                                        : ((is_primary ? 92.0f : 64.0f) + hover * 48.0f));
                Gdiplus::LinearGradientBrush floor_glow(
                    Gdiplus::PointF(0.0f, fh - glow_h), Gdiplus::PointF(0.0f, fh + 2.0f),
                    Argb(0, edge), Argb(glow_alpha, edge));
                g.FillRectangle(&floor_glow, 0.0f, fh - glow_h, fw, glow_h + 1.0f);

                if (item.CtlID == kPrimary && !is_cancel_primary && !pressed) {
                    const float cycle = std::fmod(anim_time, 4.5f);
                    if (cycle < 0.70f) {
                        const float t = cycle / 0.70f;
                        const float sx = -fh + t * (fw + fh * 2.4f);
                        const float band = static_cast<float>(Scale(24));
                        const Gdiplus::PointF pts[4] = {
                            {sx, 0.0f}, {sx + band, 0.0f}, {sx + band - fh * 0.55f, fh}, {sx - fh * 0.55f, fh}
                        };
                        Gdiplus::SolidBrush sheen(Argb(42, RGB(255, 240, 210)));
                        g.FillPolygon(&sheen, pts, 4);
                    }
                }
                g.ResetClip();
            }

            // Double chamfered metallic edge + recessed inner highlight line.
            Gdiplus::Pen rim(Argb(255, edge), enabled ? 1.3f : 1.0f);
            g.DrawPath(&rim, &path);
            if (!pressed) {
                Gdiplus::Pen top_shine(Argb(enabled ? 52 : 20, RGB(255, 255, 255)), 1.0f);
                g.DrawLine(&top_shine, cut + 1.0f, 1.5f, fw - cut - 1.0f, 1.5f);
            }
            if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
                const float inset = static_cast<float>(Scale(3));
                if (fw > inset * 2.0f && fh > inset * 2.0f) {
                    Gdiplus::GraphicsPath focus_path;
                    AddChamferRectPath(focus_path, 0.5f + inset, 0.5f + inset,
                                       fw - inset * 2.0f, fh - inset * 2.0f,
                                       max(0.0f, cut - 1.5f));
                    Gdiplus::Pen focus_pen(Gdiplus::Color(185, 224, 186, 118), 1.0f);
                    g.DrawPath(&focus_pen, &focus_path);
                }
            }
            if (draw_icon) {
                DrawLinkButtonIcon(g, static_cast<int>(item.CtlID),
                                   static_cast<float>(icon_x), static_cast<float>(icon_y),
                                   static_cast<float>(icon_px), icon_color, icon_eye_color);
            }
        }

        if (draw_dc == item.hDC) {
            FillRect(draw_dc, &bounds, Brush(draw_dc, bg_top));
            FrameRect(draw_dc, &bounds, Brush(draw_dc, edge));
        }

        SetBkMode(draw_dc, TRANSPARENT);
        if (enabled && !HighContrast()) {
            RECT shadow_rc = text_rc;
            OffsetRect(&shadow_rc, 0, 1);
            SetTextColor(draw_dc, RGB(0, 0, 0));
            DrawTextW(draw_dc, text, -1, &shadow_rc, format);
        }
        SetTextColor(draw_dc, fg);
        DrawTextW(draw_dc, text, -1, &text_rc, format);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT) &&
            (HighContrast() || draw_dc == item.hDC)) {
            InflateRect(&text_rc, -Scale(5), -Scale(5));
            DrawFocusRect(draw_dc, &text_rc);
        }

        if (draw_dc != item.hDC) {
            BitBlt(item.hDC, bounds.left, bounds.top, w, h, draw_dc, 0, 0, SRCCOPY);
            if (old_bmp) SelectObject(mem_dc, old_bmp);
        }
        if (mem_bmp) DeleteObject(mem_bmp);
        if (mem_dc) DeleteDC(mem_dc);
        if (saved_dc) RestoreDC(item.hDC, saved_dc);
    }

    void PaintLanguage(const DRAWITEMSTRUCT& item) const {
        if (item.itemID >= kLanguageCount) return;
        const bool selected = (item.itemState & ODS_SELECTED) && !(item.itemState & ODS_COMBOBOXEDIT);
        const int saved = SaveDC(item.hDC);
        if (saved && body_font) SelectObject(item.hDC, body_font);
        RECT area = item.rcItem;
        FillRect(item.hDC, &area, Brush(item.hDC, selected ? colors.cta_top : colors.field));
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, selected ? colors.cta_text : colors.text);
        area.left += Scale(8);
        DrawTextW(item.hDC, kWindowText[item.itemID].language_name, -1, &area,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (saved) RestoreDC(item.hDC, saved);
    }

    void PaintLanguageClosed(HWND control, HDC dc) const {
        RECT rc{};
        GetClientRect(control, &rc);
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) return;

        const bool enabled = IsWindowEnabled(control);
        const bool dropped = SendMessageW(control, CB_GETDROPPEDSTATE, 0, 0) != 0;
        const bool focused = GetFocus() == control;

        const int saved = SaveDC(dc);
        HDC draw_dc = dc;
        HDC mem_dc = CreateCompatibleDC(dc);
        HBITMAP mem_bmp = mem_dc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
        HBITMAP old_bmp = nullptr;
        if (mem_dc && mem_bmp) {
            old_bmp = static_cast<HBITMAP>(SelectObject(mem_dc, mem_bmp));
            draw_dc = mem_dc;
        }

        FillRect(draw_dc, &rc, Brush(draw_dc, colors.background));
        {
            Gdiplus::Graphics g(draw_dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            const float fw = static_cast<float>(w) - 1.0f;
            const float fh = static_cast<float>(h) - 1.0f;
            const float cut = static_cast<float>(Scale(4));
            Gdiplus::GraphicsPath box_path;
            AddChamferRectPath(box_path, 0.5f, 0.5f, fw, fh, cut);
            Gdiplus::SolidBrush fill(Argb(255, colors.field));
            g.FillPath(&fill, &box_path);

            // Right metallic arrow housing matching DoW II Retribution dropdowns.
            const float sep_x = fw - static_cast<float>(Scale(27));
            g.SetClip(&box_path);
            Gdiplus::LinearGradientBrush btn_fill(
                Gdiplus::PointF(sep_x, 0.0f), Gdiplus::PointF(sep_x, fh + 2.0f),
                Argb(255, colors.sec_top), Argb(255, colors.sec_bottom));
            g.FillRectangle(&btn_fill, sep_x, 0.0f, fw - sep_x + 1.0f, fh + 1.0f);
            g.ResetClip();

            const COLORREF rim = (focused || dropped) ? colors.sec_edge_hot : colors.border;
            Gdiplus::Pen border_pen(Argb(255, rim), (focused || dropped) ? 1.5f : 1.0f);
            g.DrawPath(&border_pen, &box_path);
            Gdiplus::Pen div_pen(Argb(220, colors.inner_bevel), 1.0f);
            g.DrawLine(&div_pen, sep_x, 2.0f, sep_x, fh - 1.0f);

            const float cx = sep_x + (fw - sep_x) * 0.5f;
            const float cy = fh * 0.5f;
            const float arm = static_cast<float>(Scale(4));
            Gdiplus::Pen chevron(Argb(255, enabled ? colors.sec_edge_hot : colors.subdued),
                                 max(1.4f, static_cast<float>(Scale(16)) * 0.1f));
            chevron.SetStartCap(Gdiplus::LineCapSquare);
            chevron.SetEndCap(Gdiplus::LineCapSquare);
            chevron.SetLineJoin(Gdiplus::LineJoinMiter);
            if (dropped) {
                const Gdiplus::PointF pts[3] = {{cx - arm, cy + arm * 0.45f}, {cx, cy - arm * 0.55f}, {cx + arm, cy + arm * 0.45f}};
                g.DrawLines(&chevron, pts, 3);
            } else {
                const Gdiplus::PointF pts[3] = {{cx - arm, cy - arm * 0.45f}, {cx, cy + arm * 0.55f}, {cx + arm, cy - arm * 0.45f}};
                g.DrawLines(&chevron, pts, 3);
            }
        }

        if (body_font) SelectObject(draw_dc, body_font);
        SetBkMode(draw_dc, TRANSPARENT);
        SetTextColor(draw_dc, enabled ? colors.text : colors.subdued);
        RECT text_rc{Scale(10), 0, w - Scale(30), h};
        DrawTextW(draw_dc, kWindowText[LanguageIndex(state.language)].language_name, -1, &text_rc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        if (draw_dc != dc) {
            BitBlt(dc, 0, 0, w, h, draw_dc, 0, 0, SRCCOPY);
            if (old_bmp) SelectObject(mem_dc, old_bmp);
        }
        if (mem_bmp) DeleteObject(mem_bmp);
        if (mem_dc) DeleteDC(mem_dc);
        if (saved) RestoreDC(dc, saved);
    }

    static LRESULT CALLBACK LanguageComboProc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                              UINT_PTR subclass, DWORD_PTR owner) {
        const auto* self = reinterpret_cast<const Impl*>(owner);
        if (!HighContrast() && self->has_gdiplus) {
            if (message == WM_ERASEBKGND) return 1;
            if (message == WM_PAINT) {
                PAINTSTRUCT paint{};
                self->PaintLanguageClosed(control, BeginPaint(control, &paint));
                EndPaint(control, &paint);
                return 0;
            }
            if (message == WM_PRINTCLIENT) {
                self->PaintLanguageClosed(control, reinterpret_cast<HDC>(wparam));
                return 0;
            }
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, LanguageComboProc, subclass);
        const auto result = DefSubclassProc(control, message, wparam, lparam);
        if (message == CB_SETCURSEL || message == WM_ENABLE || message == WM_SETFOCUS ||
            message == WM_KILLFOCUS || message == WM_LBUTTONUP) {
            InvalidateRect(control, nullptr, FALSE);
        }
        return result;
    }

    void PaintSettingsCheckbox(HWND control, HDC dc) const {
        const int saved = SaveDC(dc);
        if (saved && body_font) SelectObject(dc, body_font);
        RECT area{};
        GetClientRect(control, &area);
        FillRect(dc, &area, Brush(dc, colors.background));
        const bool enabled = IsWindowEnabled(control);
        const bool checked = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
        const LONG box = Scale(15);
        const LONG top = (area.bottom - box) / 2;

        if (!HighContrast() && has_gdiplus) {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::GraphicsPath box_path;
            AddChamferRectPath(box_path, 0.5f, static_cast<float>(top) + 0.5f,
                               static_cast<float>(box), static_cast<float>(box), static_cast<float>(Scale(2)));
            Gdiplus::SolidBrush fill(Argb(255, checked && enabled ? colors.cta_edge : colors.field));
            g.FillPath(&fill, &box_path);
            Gdiplus::Pen rim(Argb(255, checked && enabled ? colors.cta_edge_hot : colors.border), 1.0f);
            g.DrawPath(&rim, &box_path);
            if (checked && enabled) {
                Gdiplus::Pen tick(Argb(255, colors.background), max(1.6f, static_cast<float>(Scale(2))));
                tick.SetStartCap(Gdiplus::LineCapSquare);
                tick.SetEndCap(Gdiplus::LineCapSquare);
                tick.SetLineJoin(Gdiplus::LineJoinMiter);
                const float x0 = static_cast<float>(box) * 0.23f;
                const float y0 = static_cast<float>(top) + static_cast<float>(box) * 0.52f;
                const float x1 = static_cast<float>(box) * 0.44f;
                const float y1 = static_cast<float>(top) + static_cast<float>(box) * 0.74f;
                const float x2 = static_cast<float>(box) * 0.79f;
                const float y2 = static_cast<float>(top) + static_cast<float>(box) * 0.28f;
                g.DrawLine(&tick, x0, y0, x1, y1);
                g.DrawLine(&tick, x1, y1, x2, y2);
            }
        } else {
            RECT box_rect{0, top, box, top + box};
            FillRect(dc, &box_rect, Brush(dc, checked && enabled ? colors.cta_edge : colors.field));
            FrameRect(dc, &box_rect, Brush(dc, checked && enabled ? colors.cta_edge : colors.border));
            if (checked && enabled) {
                SetTextColor(dc, colors.cta_text);
                SetBkMode(dc, TRANSPARENT);
                DrawTextW(dc, L"X", -1, &box_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }

        area.left = Scale(23);
        wchar_t caption[128]{};
        GetWindowTextW(control, caption, ARRAYSIZE(caption));
        SetTextColor(dc, enabled ? colors.text : colors.subdued);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, caption, -1, &area, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_HIDEPREFIX);
        if (GetFocus() == control) DrawFocusRect(dc, &area);
        if (saved) RestoreDC(dc, saved);
    }

    static LRESULT CALLBACK SettingsCheckboxProc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                                 UINT_PTR subclass, DWORD_PTR owner) {
        const auto* self = reinterpret_cast<const Impl*>(owner);
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            self->PaintSettingsCheckbox(control, BeginPaint(control, &paint));
            EndPaint(control, &paint);
            return 0;
        }
        if (message == WM_PRINTCLIENT) {
            self->PaintSettingsCheckbox(control, reinterpret_cast<HDC>(wparam));
            return 0;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, SettingsCheckboxProc, subclass);
        const auto result = DefSubclassProc(control, message, wparam, lparam);
        if (message == BM_SETCHECK || message == WM_ENABLE || message == WM_SETFOCUS || message == WM_KILLFOCUS)
            InvalidateRect(control, nullptr, FALSE);
        return result;
    }

    void PaintJoinPlaceholder(HWND control, HDC dc) const {
        if (!dc || GetWindowTextLengthW(control) != 0) return;
        const wchar_t* placeholder = Captions().join_placeholder;
        if (!placeholder || !*placeholder) return;
        const int saved = SaveDC(dc);
        RECT rc{};
        SendMessageW(control, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
        if (rc.right <= rc.left || rc.bottom <= rc.top) GetClientRect(control, &rc);
        rc.left += Scale(2);
        if (body_font) SelectObject(dc, body_font);
        SetBkMode(dc, TRANSPARENT);
        const COLORREF color = HighContrast()
            ? colors.subdued
            : BlendRgb(colors.subdued, colors.field, 0.28f);
        SetTextColor(dc, color);
        DrawTextW(dc, placeholder, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (saved) RestoreDC(dc, saved);
    }

    static LRESULT CALLBACK JoinInputProc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR subclass, DWORD_PTR owner) {
        auto* self = reinterpret_cast<Impl*>(owner);
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(control, JoinInputProc, subclass);
            return DefSubclassProc(control, message, wparam, lparam);
        }
        const LRESULT result = DefSubclassProc(control, message, wparam, lparam);
        if (message == WM_PAINT) {
            if (GetWindowTextLengthW(control) == 0) {
                const bool focused = GetFocus() == control;
                if (focused) HideCaret(control);
                if (HDC dc = GetDC(control)) {
                    self->PaintJoinPlaceholder(control, dc);
                    ReleaseDC(control, dc);
                }
                if (focused) ShowCaret(control);
            }
        } else if (message == WM_PRINTCLIENT) {
            self->PaintJoinPlaceholder(control, reinterpret_cast<HDC>(wparam));
        } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS ||
                   message == WM_ENABLE || message == WM_SETTEXT) {
            self->join_was_empty = GetWindowTextLengthW(control) == 0;
            InvalidateRect(control, nullptr, TRUE);
        }
        return result;
    }

    static LRESULT CALLBACK TrackedButtonProc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                              UINT_PTR subclass, DWORD_PTR owner) {
        auto* self = reinterpret_cast<Impl*>(owner);
        const int ctl_id = GetDlgCtrlID(control);
        const int slot = ButtonSlotFromId(ctl_id);
        if (message == WM_SETCURSOR && IsLinkButtonId(ctl_id)) {
            SetCursor(LoadCursor(nullptr, IDC_HAND));
            return TRUE;
        }
        if (message == WM_MOUSEMOVE && slot >= 0 && !self->button_hot[slot]) {
            self->button_hot[slot] = true;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, control, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(control, nullptr, FALSE);
        } else if (message == WM_MOUSELEAVE && slot >= 0) {
            self->button_hot[slot] = false;
            InvalidateRect(control, nullptr, FALSE);
        } else if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(control, TrackedButtonProc, subclass);
        }
        return DefSubclassProc(control, message, wparam, lparam);
    }

    LRESULT ControlColors(HDC dc, HWND control) const {
        COLORREF background = colors.background;
        COLORREF foreground = colors.text;
        if (control == folder || control == join_input) background = colors.field;
        if (control == remove_settings && !IsWindowEnabled(control)) foreground = colors.subdued;
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, background);
        SetTextColor(dc, foreground);
        return reinterpret_cast<LRESULT>(Brush(dc, background));
    }

    void Request(LauncherAction action, std::wstring directory, bool delete_settings = false,
                 std::wstring join_text = {}) {
        handling_request = true;
        handler(view, {action, std::move(directory), delete_settings, state.language, std::move(join_text)});
        handling_request = false;
    }

    void ConfirmFolder(std::wstring selected) {
        applying_folder = true;
        Request(LauncherAction::GameDirectoryChanged, std::move(selected));
    }

    void BrowseForGame() {
        picking_folder = true;
        std::wstring selected;
        const WindowText& text = Captions();
        const HRESULT result = PickGameFolder(window, text.browse_title, FolderText(), &selected);
        if (FAILED(result) && result != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            MessageBoxW(window, text.browse_error, product_title, MB_OK | MB_ICONERROR);
        }
        picking_folder = false;
        if (SUCCEEDED(result) && !selected.empty()) {
            SetWindowTextW(folder, selected.c_str());
            ConfirmFolder(std::move(selected));
        } else if (deferred_remote_check && !state.busy && !handling_request && !confirming_remove) {
            deferred_remote_check = false;
            PostMessageW(window, kRemoteUpdateCheckDoneMsg, 0, 0);
        }
    }

    bool ConfirmRemove(bool delete_settings) {
        confirming_remove = true;
        const wchar_t* prompt = LauncherRemoveConfirmText(state.language, delete_settings);
        const int answer = MessageBoxW(window, prompt, product_title,
                                       MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        confirming_remove = false;
        // Skip re-posting when confirmed: self-removal calls PostQuitMessage(0), while non-quitting removes drain via SetState.
        if (answer != IDYES && (!queued_copydata_uri.empty() || auto_join.IsPending()) &&
            !state.busy && !handling_request && !picking_folder) {
            PostMessageW(window, kAutoJoinTrigger, 0, 0);
        }
        if (answer != IDYES && deferred_remote_check && !state.busy && !handling_request && !picking_folder) {
            deferred_remote_check = false;
            PostMessageW(window, kRemoteUpdateCheckDoneMsg, 0, 0);
        }
        return answer == IDYES;
    }

    void ChangeLanguage() {
        const LRESULT row = SendMessageW(language, CB_GETCURSEL, 0, 0);
        if (row < 0 || static_cast<size_t>(row) >= kLanguageCount) return;
        const auto selection = static_cast<LauncherLanguage>(row);
        if (selection == state.language) return;
        state.language = selection;
        UpdateControls();
        Request(LauncherAction::LanguageChanged, state.game_directory);
    }

    void OnCommand(WPARAM command, LPARAM control) {
        const WORD id = LOWORD(command);
        const WORD event = HIWORD(command);
        if (id == IDCANCEL && !control) {
            if (state.busy && state.can_cancel && !handling_request && !picking_folder && !confirming_remove) {
                Request(LauncherAction::CancelRemoteUpdate, state.game_directory);
                return;
            }
            SendMessageW(window, WM_CLOSE, 0, 0);
            return;
        }
        if ((id == kFolder || id == kJoinInput) && remove) {
            if (event == EN_CHANGE) {
                if (id == kJoinInput && join_input) {
                    const bool now_empty = GetWindowTextLengthW(join_input) == 0;
                    if (now_empty != join_was_empty) {
                        join_was_empty = now_empty;
                        InvalidateRect(join_input, nullptr, TRUE);
                    }
                }
                UpdateAvailability();
            }
            if (event == EN_SETFOCUS || event == EN_KILLFOCUS) InvalidateRect(window, nullptr, FALSE);
            return;
        }
        if (handling_request || picking_folder || confirming_remove) return;
        if (event == BN_CLICKED && IsLinkButtonId(id)) {
            switch (id) {
            case kKofi: OpenExternalUrl(window, kKofiUrl); break;
            case kDiscord: OpenExternalUrl(window, kDiscordUrl); break;
            case kWebsite: OpenExternalUrl(window, kWebsiteUrl); break;
            case kFsPatreon:
                if (state.theme == LauncherTheme::FinalStand) OpenExternalUrl(window, kFsPatreonUrl);
                break;
            case kFsDiscord:
                if (state.theme == LauncherTheme::FinalStand) OpenExternalUrl(window, kFsDiscordUrl);
                break;
            default: break;
            }
            return;
        }
        if (state.busy) {
            if (state.can_cancel && event == BN_CLICKED && id == kPrimary) {
                Request(LauncherAction::CancelRemoteUpdate, state.game_directory);
            }
            return;
        }
        if (id == kLanguage) {
            if (event == CBN_SELENDOK ||
                (event == CBN_SELCHANGE && !SendMessageW(language, CB_GETDROPPEDSTATE, 0, 0))) {
                ChangeLanguage();
            }
            return;
        }
        if (event != BN_CLICKED) return;
        if (id == kBrowse) {
            if (state.can_browse) BrowseForGame();
            return;
        }
        if (edited_folder) {
            if (id == kApply && state.can_browse) ConfirmFolder(FolderText());
            return;
        }
        switch (id) {
        case kJoinButton:
            auto_join.Cancel();
            if (JoinInputHasNonSpace()) {
                Request(LauncherAction::JoinLobby, state.game_directory, false, JoinInputText());
            }
            break;
        case kPrimary:
            auto_join.Cancel();
            if (state.can_use_primary) {
                const LauncherAction action = state.primary_action == LauncherPrimaryAction::Play
                    ? LauncherAction::Play
                    : (state.primary_action == LauncherPrimaryAction::Update && state.remote_update_action
                        ? LauncherAction::RemoteUpdate
                        : LauncherAction::Install);
                Request(action, state.game_directory);
            }
            break;
        case kReinstall:
            auto_join.Cancel();
            if (state.can_reinstall) Request(LauncherAction::Reinstall, state.game_directory);
            break;
        case kRemove:
            auto_join.Cancel();
            if (state.can_remove) {
                const bool checked = SendMessageW(remove_settings, BM_GETCHECK, 0, 0) == BST_CHECKED;
                if (ConfirmRemove(checked)) {
                    Request(LauncherAction::Remove, state.game_directory, checked);
                }
            }
            break;
        default:
            break;
        }
    }

    void OnAnimationTick() {
        const float dt = static_cast<float>(kAnimationFrameMs) / 1000.0f;
        anim_time += dt;
        StepEmbers(dt);

        for (int i = 0; i < kBtnCount; ++i) {
            const float target = button_hot[i] ? 1.0f : 0.0f;
            const float diff = target - button_hover[i];
            if (std::fabs(diff) > 0.01f) {
                const float step = (diff > 0.0f ? 1.0f : -1.0f) * min(std::fabs(diff), dt * 7.5f);
                button_hover[i] += step;
                if (HWND btn = ButtonHandle(i)) InvalidateRect(btn, nullptr, FALSE);
            }
        }
        const float cycle = std::fmod(anim_time, 4.5f);
        if (cycle < 0.76f && primary && IsWindowEnabled(primary)) {
            InvalidateRect(primary, nullptr, FALSE);
        }

        const RECT area = ClientArea();
        const RECT hero_rc = Pixels(0, 0, area.right, kHeroHeight);
        InvalidateRect(window, &hero_rc, FALSE);
        const RECT status_rc = Pixels(28, kStatusPanelTop, area.right - 28, area.bottom - 142);
        InvalidateRect(window, &status_rc, FALSE);
    }

    bool HandleEditingKey(const MSG& message) const {
        if (message.message == WM_KEYDOWN && (message.hwnd == folder || message.hwnd == join_input) &&
            message.wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(message.hwnd, EM_SETSEL, 0, -1);
            return true;
        }
        if (message.message != WM_KEYDOWN || message.wParam != VK_RETURN ||
            (message.hwnd != window && !IsChild(window, message.hwnd))) return false;
        HWND target = GetFocus();
        if (target == language || IsChild(language, target)) return false;
        if (target == folder) target = apply;
        if (target == join_input) target = join_button;
        if (target == window) target = primary;
        if (target && IsWindowEnabled(target) && !(message.lParam & 0x40000000L)) {
            SendMessageW(target, BM_CLICK, 0, 0);
        }
        return true;
    }

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<const CREATESTRUCTW*>(lparam)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->HandleMessage(message, wparam, lparam)
                    : DefWindowProcW(hwnd, message, wparam, lparam);
    }

    LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
        switch (message) {
        case WM_CREATE:
            if (!CreateControls()) return -1;
            state_target = window;
            if (state.waiting_for_game_exit) SetTimer(window, kGameSessionTimer, kGameSessionPollMs, nullptr);
            UpdateWindowChrome(window);
            if (auto_join.IsPending()) PostMessageW(window, kAutoJoinTrigger, 0, 0);
            PostMessageW(window, kStartupActionTrigger, 0, 0);
            return 0;
        case WM_GETMINMAXINFO: {
            const RECT minimum = WindowBounds(kMinWidth, kMinHeight, dpi);
            auto& sizes = *reinterpret_cast<MINMAXINFO*>(lparam);
            sizes.ptMinTrackSize.x = minimum.right - minimum.left;
            sizes.ptMinTrackSize.y = minimum.bottom - minimum.top;
            return 0;
        }
        case WM_SIZE:
            SyncAnimationTimer();
            if (wparam != SIZE_MINIMIZED && remove) Layout();
            return 0;
        case WM_SETTINGCHANGE:
        case WM_SYSCOLORCHANGE:
            colors = WindowPalette(state.theme);
            UpdateWindowChrome(window);
            ApplyControlTheme(language, HighContrast() ? L"" : L"DarkMode_CFD");
            SyncAnimationTimer();
            {
                RECT client_px{};
                GetClientRect(window, &client_px);
                RebuildScaledBanner(client_px.right, Scale(kHeroHeight));
            }
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE);
            return 0;
        case WM_ACTIVATE:
            if (initial_show_complete && LOWORD(wparam) != WA_INACTIVE && !HIWORD(wparam) && state_target && !state.busy &&
                !edited_folder && !handling_request && !picking_folder && !confirming_remove &&
                auto_join.ShouldRefreshOnActivate(!queued_copydata_uri.empty())) {
                Request(LauncherAction::Refresh, state.game_directory);
            }
            break;
        case WM_TIMER:
            if (wparam == kGameSessionTimer) {
                if (state.waiting_for_game_exit && !state.busy && !edited_folder &&
                    !handling_request && !picking_folder && !confirming_remove) {
                    Request(LauncherAction::GameSessionPoll, state.game_directory);
                }
                return 0;
            }
            if (wparam == kAnimationTimer) {
                OnAnimationTick();
                return 0;
            }
            break;
        case WM_COMMAND:
            OnCommand(wparam, lparam);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
            return ControlColors(reinterpret_cast<HDC>(wparam), reinterpret_cast<HWND>(lparam));
        case WM_CTLCOLORLISTBOX:
            return reinterpret_cast<LRESULT>(Brush(reinterpret_cast<HDC>(wparam), colors.field));
        case WM_MEASUREITEM: {
            auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
            if (item.CtlID != kLanguage) break;
            item.itemHeight = Scale(23);
            return TRUE;
        }
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            if (item.CtlID == kLanguage) PaintLanguage(item);
            else PaintButton(item);
            return TRUE;
        }
        case WM_COPYDATA: {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
            if (!cds || cds->dwData != kJoinUriCopyDataMagic || !cds->lpData ||
                cds->cbData < sizeof(wchar_t) || cds->cbData > 258u * sizeof(wchar_t) ||
                (cds->cbData % sizeof(wchar_t)) != 0u) {
                return FALSE;
            }
            const auto* raw = static_cast<const wchar_t*>(cds->lpData);
            const size_t max_chars = cds->cbData / sizeof(wchar_t);
            size_t len = 0u;
            while (len < max_chars && raw[len] != L'\0') ++len;
            if (len == 0u) return FALSE;
            if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(window);
            queued_copydata_uri.assign(raw, len);
            if (!state.busy && !handling_request && !picking_folder && !confirming_remove) {
                PostMessageW(window, kAutoJoinTrigger, 0, 0);
            }
            return TRUE;
        }
        case kAutoJoinTrigger:
            if (!state.busy && !handling_request && !picking_folder && !confirming_remove) {
                if (!queued_copydata_uri.empty()) {
                    std::wstring uri = std::move(queued_copydata_uri);
                    queued_copydata_uri.clear();
                    if (join_input) SetWindowTextW(join_input, uri.c_str());
                    UpdateAvailability();
                    Request(LauncherAction::JoinUriReceived, state.game_directory, false, std::move(uri));
                } else if (auto_join.Consume()) {
                    Request(LauncherAction::JoinLobby, state.game_directory, false, JoinInputText());
                }
            }
            return 0;
        case kApplyState:
            ReceiveState();
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case kStartupActionTrigger:
            if (!handling_request && !picking_folder && !confirming_remove) {
                Request(LauncherAction::StartupCheck, state.game_directory);
            }
            return 0;
        case kRemoteUpdateCheckDoneMsg:
            if (!state.busy && !handling_request && !picking_folder && !confirming_remove) {
                Request(LauncherAction::RemoteUpdateCheckDone, state.game_directory);
            } else {
                deferred_remote_check = true;
            }
            return 0;
        case kRemoteUpdateReadyToSwap:
            if (!handling_request && !picking_folder && !confirming_remove) {
                Request(LauncherAction::RemoteUpdateReadyToSwap, state.game_directory);
            } else {
                deferred_ready_to_swap = true;
            }
            return 0;
        case WM_CLOSE:
            if (state.busy && state.can_cancel && !handling_request && !picking_folder && !confirming_remove) {
                Request(LauncherAction::CancelRemoteUpdate, state.game_directory);
                return 0;
            }
            if (!state.busy && !handling_request && !picking_folder && !confirming_remove) DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            if (anim_timer_running) {
                KillTimer(window, kAnimationTimer);
                anim_timer_running = false;
            }
            if (!handling_request) {
                Request(LauncherAction::WindowClosing, state.game_directory);
            }
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            AcquireSRWLockExclusive(&state_lock);
            state_target = nullptr;
            state_queued = false;
            ReleaseSRWLockExclusive(&state_lock);
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            break;
        default:
            break;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
};

void LauncherWindow::set_state(LauncherViewState state) {
    impl_.SetState(std::move(state));
}

bool LauncherWindow::post_state(LauncherViewState state) {
    return impl_.QueueState(std::move(state));
}

bool LauncherWindow::post_remote_update_ready_to_swap() {
    return impl_.PostReadyToSwap();
}

HWND LauncherWindow::hwnd() const {
    return impl_.window;
}

bool ForwardJoinUriToExistingWindow(LauncherTheme theme, const std::wstring& join_uri) {
    if (join_uri.empty() || join_uri.size() > 256u) return false;
    HWND existing = FindWindowW(LauncherWindowClassName(theme), nullptr);
    if (!existing) return false;
    DWORD pid = 0u;
    GetWindowThreadProcessId(existing, &pid);
    if (pid != 0u) AllowSetForegroundWindow(pid);
    COPYDATASTRUCT cds{};
    cds.dwData = kJoinUriCopyDataMagic;
    cds.cbData = static_cast<DWORD>((join_uri.size() + 1u) * sizeof(wchar_t));
    cds.lpData = const_cast<wchar_t*>(join_uri.c_str());
    DWORD_PTR result = 0u;
    const LRESULT sent = SendMessageTimeoutW(
        existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
        SMTO_ABORTIFHUNG | SMTO_NORMAL, 3000u, &result);
    return sent != 0 && result != 0u;
}

bool FocusExistingLauncherWindow(LauncherTheme theme) {
    HWND existing = FindWindowW(LauncherWindowClassName(theme), nullptr);
    if (!existing) return false;
    DWORD pid = 0u;
    GetWindowThreadProcessId(existing, &pid);
    if (pid != 0u) AllowSetForegroundWindow(pid);
    if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
    SetForegroundWindow(existing);
    return true;
}

int run_launcher_window(HINSTANCE instance, const wchar_t* product_title,
                        LauncherViewState initial_state, const LauncherActionHandler& handler,
                        bool no_activate, unsigned target_display) {
    if (!product_title || !handler) return 1;
    SetProcessDPIAware();
    GdiplusScope gdiplus;
    const wchar_t* window_class = LauncherWindowClassName(initial_state.theme);
    LauncherWindow::Impl impl(instance, product_title, std::move(initial_state), handler, gdiplus.active);
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = LauncherWindow::Impl::WindowProc;
    cls.hInstance = instance;
    cls.hIcon = impl.large_icon;
    cls.hIconSm = impl.small_icon;
    cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
    cls.lpszClassName = window_class;
    if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;

    const RECT bounds = WindowBounds(kDefaultWidth, kDefaultHeight, impl.dpi);
    int width = bounds.right - bounds.left;
    int height = bounds.bottom - bounds.top;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    RECT work_area{};
    bool have_work_area = false;
    if (target_display != 0u) {
        have_work_area = lss::win32::FindDisplayWorkArea(target_display, &work_area);
    }
    if (!have_work_area && no_activate) {
        have_work_area = lss::win32::FindSecondaryMonitorWorkArea(&work_area);
    }
    if (!have_work_area) {
        have_work_area = SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0) != FALSE;
    }
    if (have_work_area) {
        const RECT minimum = WindowBounds(kMinWidth, kMinHeight, impl.dpi);
        const LONG work_width = work_area.right - work_area.left;
        const LONG work_height = work_area.bottom - work_area.top;
        if (width > work_width && work_width >= minimum.right - minimum.left) width = work_width;
        if (height > work_height && work_height >= minimum.bottom - minimum.top) height = work_height;
        if (no_activate) {
            const LONG offset_x = work_width > width + 80 ? 40 : (work_width - width) / 2;
            const LONG offset_y = work_height > height + 80 ? 40 : (work_height - height) / 2;
            x = work_area.left + offset_x;
            y = work_area.top + offset_y;
        } else {
            x = work_area.left + (work_width - width) / 2;
            y = work_area.top + (work_height - height) / 2;
        }
    }
    HWND window = CreateWindowExW(0, window_class, product_title, kWindowStyle, x, y,
                                  width, height, nullptr, nullptr, instance, &impl);
    if (!window) return 1;
    if (no_activate) {
        ShowWindow(window, SW_SHOWNOACTIVATE);
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        ShowWindow(window, SW_SHOWNORMAL);
    }
    impl.initial_show_complete = true;
    SendMessageW(window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS | UISF_HIDEACCEL), 0);
    if (!no_activate) {
        if (IsWindowEnabled(impl.primary)) SetFocus(impl.primary);
        else if (IsWindowEnabled(impl.folder)) SetFocus(impl.folder);
        else SetFocus(impl.language);
    }

    MSG message{};
    BOOL received = 0;
    while ((received = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (impl.HandleEditingKey(message) || IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (IsWindow(window)) DestroyWindow(window);
    return received < 0 ? 1 : static_cast<int>(message.wParam);
}

} // namespace lss_launcher
