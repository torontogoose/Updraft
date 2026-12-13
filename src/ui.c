/* Updraft - settings window, curve editor, diagnostics window, tray icon. */
#include "app.h"

#include <commctrl.h>
#include <math.h>
#include <shellapi.h>
#include <stdarg.h>
#include <wchar.h>
#include <windowsx.h>

#include "autostart.h"
#include "resource.h"
#include "sensors.h"

#define DEG L"°C"
#define DOT L" · "

static const WCHAR *const k_effects[CL_EFFECT_COUNT] = { L"Solid", L"Breathing", L"Color gradient", L"Color chase" };
static const WCHAR *const k_colors[CL_COLOR_COUNT] = { L"Red", L"Green", L"Blue", L"Purple", L"Orange" };
static const WCHAR *const k_sensors[CL_SENSOR_COUNT] = { L"Hottest of CPU / GPU", L"CPU", L"GPU" };

/* ------------------------------------------------------------- layout */

typedef struct {
    int id;
    const WCHAR *cls;
    const WCHAR *text;
    DWORD style;
    short x, y, w, h; /* 96-DPI units */
} ctl_t;

#define BTN  L"BUTTON"
#define STC  L"STATIC"
#define CMB  L"COMBOBOX"
#define CHK  (BS_AUTOCHECKBOX | WS_TABSTOP)
#define RAD  (BS_AUTORADIOBUTTON)
#define TXT  (SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS)
#define DROP (CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP)
#define TRK  (TBS_HORZ | TBS_NOTICKS | TBS_BOTH | WS_TABSTOP)

static const ctl_t k_ui[] = {
    { IDC_STATUS1, STC, L"", TXT, 16, 10, 758, 18 },
    { IDC_STATUS2, STC, L"", TXT, 16, 30, 758, 18 },
    { IDC_GRP_FAN, BTN, L"Fan", BS_GROUPBOX, 10, 54, 510, 406 },
    { IDC_MODE_LOW, BTN, L"Auto Low", RAD | WS_GROUP | WS_TABSTOP, 24, 76, 110, 22 },
    { IDC_MODE_MED, BTN, L"Auto Medium", RAD, 138, 76, 120, 22 },
    { IDC_MODE_HIGH, BTN, L"Auto High", RAD, 262, 76, 110, 22 },
    { IDC_MODE_MANUAL, BTN, L"Manual", RAD, 24, 100, 110, 22 },
    { IDC_MODE_CURVE, BTN, L"Custom curve", RAD, 138, 100, 150, 22 },
    { IDC_MAN_LABEL, STC, L"Speed", TXT | WS_GROUP, 24, 132, 50, 20 },
    { IDC_MAN_SLIDER, TRACKBAR_CLASSW, L"", TRK, 74, 127, 250, 30 },
    { IDC_MAN_VALUE, STC, L"", TXT, 328, 132, 76, 20 },
    { IDC_MAN_DIAL, BTN, L"Cooler dial", CHK, 406, 130, 108, 22 },
    { IDC_SENSOR_LABEL, STC, L"Sensor", TXT, 24, 168, 50, 20 },
    { IDC_SENSOR, CMB, L"", DROP, 74, 164, 200, 200 },
    { IDC_HYST, BTN, L"Hold speed within ±3 °C", CHK, 288, 166, 226, 22 },
    { IDC_CURVE, CL_CURVE_CLASS, L"", 0, 24, 196, 482, 200 },
    { IDC_PRESET_LABEL, STC, L"Load a preset into the curve:", TXT, 24, 407, 180, 20 },
    { IDC_PRESET_LOW, BTN, L"Low", BS_PUSHBUTTON | WS_TABSTOP, 206, 402, 60, 26 },
    { IDC_PRESET_MED, BTN, L"Medium", BS_PUSHBUTTON | WS_TABSTOP, 270, 402, 76, 26 },
    { IDC_PRESET_HIGH, BTN, L"High", BS_PUSHBUTTON | WS_TABSTOP, 350, 402, 60, 26 },
    { IDC_CURVE_HINT, STC, L"Drag a point to move it \u00B7 double-click adds one \u00B7 right-click deletes one", TXT, 24, 434, 490, 20 },
    { IDC_GRP_LIGHT, BTN, L"Lighting", BS_GROUPBOX, 530, 54, 250, 206 },
    { IDC_LIGHT_ON, BTN, L"Lights on", CHK, 544, 76, 220, 22 },
    { IDC_EFFECT_LABEL, STC, L"Effect", TXT, 544, 106, 54, 20 },
    { IDC_EFFECT, CMB, L"", DROP, 600, 102, 166, 200 },
    { IDC_COLOR_LABEL, STC, L"Color", TXT, 544, 136, 54, 20 },
    { IDC_COLOR, CMB, L"", DROP, 600, 132, 166, 200 },
    { IDC_BRIGHT_LABEL, STC, L"", TXT, 544, 164, 220, 18 },
    { IDC_BRIGHT, TRACKBAR_CLASSW, L"", TRK, 538, 180, 234, 28 },
    { IDC_LSPEED_LABEL, STC, L"", TXT, 544, 208, 220, 18 },
    { IDC_LSPEED, TRACKBAR_CLASSW, L"", TRK, 538, 224, 234, 28 },
    { IDC_GRP_OPT, BTN, L"Options", BS_GROUPBOX, 530, 266, 250, 194 },
    { IDC_POWER, BTN, L"Cooler power", CHK, 544, 288, 224, 22 },
    { IDC_AUTOSTART, BTN, L"Start with Windows", CHK, 544, 312, 224, 22 },
    { IDC_OFF_SLEEP, BTN, L"Turn cooler off on sleep / shutdown", CHK | BS_MULTILINE, 544, 336, 226, 40 },
    { IDC_DIAG, BTN, L"Diagnostics…", BS_PUSHBUTTON | WS_TABSTOP, 544, 420, 108, 28 },
    { IDC_ADMIN, BTN, L"Run as admin", BS_PUSHBUTTON | WS_TABSTOP, 658, 420, 112, 28 },
    /* same place as "Run as admin": PawnIO missing vs. installed-but-needs-admin never overlap */
    { IDC_GETSENSOR, BTN, L"Get CPU sensor", BS_PUSHBUTTON | WS_TABSTOP, 658, 420, 112, 28 },
};
#define UI_W 790
#define UI_H 468

/* one font set per window: the two windows may sit on monitors with different DPI */
typedef struct {
    UINT dpi;
    HFONT normal, bold, mono;
} fonts_t;
static fonts_t s_uif = { 96, NULL, NULL, NULL }, s_dgf = { 96, NULL, NULL, NULL };
static bool s_syncing;
static WCHAR s_last_status[2][256];

static int scd(UINT dpi, int v) { return MulDiv(v, (int)dpi, 96); }
static int sc(int v) { return scd(s_uif.dpi, v); } /* settings window / curve control */

static HFONT mkfont(UINT dpi, int weight, const WCHAR *face, DWORD pitch)
{
    return CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, pitch, face);
}

static void free_fonts(fonts_t *f)
{
    if (f->normal) DeleteObject(f->normal);
    if (f->bold) DeleteObject(f->bold);
    if (f->mono) DeleteObject(f->mono);
    f->normal = f->bold = f->mono = NULL;
}

static void make_fonts(fonts_t *f, UINT dpi, bool mono)
{
    free_fonts(f);
    f->dpi = dpi;
    f->normal = mkfont(dpi, FW_NORMAL, L"Segoe UI", DEFAULT_PITCH);
    f->bold = mkfont(dpi, FW_SEMIBOLD, L"Segoe UI", DEFAULT_PITCH);
    if (mono)
        f->mono = mkfont(dpi, FW_NORMAL, L"Consolas", FIXED_PITCH);
}

static void layout(HWND w, const ctl_t *t, int n, const fonts_t *f)
{
    for (int i = 0; i < n; i++) {
        HWND c = GetDlgItem(w, t[i].id);
        if (!c) continue;
        SetWindowPos(c, NULL, scd(f->dpi, t[i].x), scd(f->dpi, t[i].y), scd(f->dpi, t[i].w), scd(f->dpi, t[i].h),
                     SWP_NOZORDER | SWP_NOACTIVATE);
        HFONT font = f->normal;
        if (t[i].id == IDC_STATUS1) font = f->bold;
        else if (t[i].id == IDC_DIAG_TEXT && f->mono) font = f->mono;
        SendMessageW(c, WM_SETFONT, (WPARAM)font, FALSE);
    }
}

static void create_controls(HWND w, const ctl_t *t, int n, const fonts_t *f)
{
    for (int i = 0; i < n; i++)
        CreateWindowExW(0, t[i].cls, t[i].text, WS_CHILD | WS_VISIBLE | t[i].style, 0, 0, 10, 10, w,
                        (HMENU)(INT_PTR)t[i].id, g.hinst, NULL);
    layout(w, t, n, f);
}

static void set_text_if_changed(HWND w, int id, const WCHAR *txt)
{
    WCHAR cur[256];
    HWND c = GetDlgItem(w, id);
    if (!c) return;
    GetWindowTextW(c, cur, 256);
    if (wcscmp(cur, txt) != 0)
        SetWindowTextW(c, txt);
}

/* Window placement centred on the monitor under the cursor, sized for its DPI. */
static void place_window(HWND w, int cw, int ch, DWORD style, DWORD exstyle)
{
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO mi;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    RECT r = { 0, 0, MulDiv(cw, (int)GetDpiForWindow(w), 96), MulDiv(ch, (int)GetDpiForWindow(w), 96) };
    AdjustWindowRectExForDpi(&r, style, FALSE, exstyle, GetDpiForWindow(w));
    int ww = r.right - r.left, hh = r.bottom - r.top;
    RECT wa = mi.rcWork;
    int x = wa.left + ((wa.right - wa.left) - ww) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - hh) / 2;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    SetWindowPos(w, NULL, x, y, ww, hh, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* -------------------------------------------------------- curve control */

#define AX_T0 20.0
#define AX_T1 105.0
#define AX_R1 3000.0

typedef struct {
    int drag, hover;
} curve_state_t;
static curve_state_t s_cv = { -1, -1 };

static bool curve_editable(void) { return g.cfg.mode == CL_MODE_CURVE; }

static void curve_plot_rect(HWND w, RECT *p)
{
    RECT rc;
    GetClientRect(w, &rc);
    p->left = sc(44);
    p->top = sc(10);
    p->right = rc.right - sc(12);
    p->bottom = rc.bottom - sc(24);
    if (p->right <= p->left) p->right = p->left + 1;
    if (p->bottom <= p->top) p->bottom = p->top + 1;
}

static int cx_of(const RECT *p, double t) { return p->left + (int)lround((t - AX_T0) * (p->right - p->left) / (AX_T1 - AX_T0)); }
static int cy_of(const RECT *p, double r) { return p->bottom - (int)lround(r * (p->bottom - p->top) / AX_R1); }
static double t_of(const RECT *p, int x) { return AX_T0 + (double)(x - p->left) * (AX_T1 - AX_T0) / (p->right - p->left); }
static double r_of(const RECT *p, int y) { return (double)(p->bottom - y) * AX_R1 / (p->bottom - p->top); }

static int curve_hit(HWND w, int x, int y)
{
    RECT p;
    curve_plot_rect(w, &p);
    const cl_curve_t *c = &g.cfg.curve;
    int best = -1, bd = sc(10) * sc(10);
    for (int i = 0; i < c->n; i++) {
        int dx = cx_of(&p, c->temp[i]) - x, dy = cy_of(&p, c->rpm[i]) - y;
        int d = dx * dx + dy * dy;
        if (d <= bd) { bd = d; best = i; }
    }
    return best;
}

static void curve_paint(HWND w)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(w, &ps);
    RECT rc;
    GetClientRect(w, &rc);
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ obmp = SelectObject(dc, bmp);
    HGDIOBJ ofont = SelectObject(dc, s_uif.normal);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
    SetBkMode(dc, TRANSPARENT);

    RECT p;
    curve_plot_rect(w, &p);
    bool edit = curve_editable();
    COLORREF accent = edit ? RGB(0, 103, 192) : RGB(120, 150, 185);

    /* grid + labels */
    HPEN grid = CreatePen(PS_SOLID, 1, RGB(228, 228, 228));
    HGDIOBJ opn = SelectObject(dc, grid);
    SetTextColor(dc, RGB(110, 110, 110));
    WCHAR lab[16];
    for (int t = 20; t <= 100; t += 10) {
        int x = cx_of(&p, t);
        MoveToEx(dc, x, p.top, NULL);
        LineTo(dc, x, p.bottom);
        fmtw(lab, 16, t == 100 ? L"%d" DEG : L"%d", t);
        RECT tr = { x - sc(24), p.bottom + sc(3), x + sc(24), rc.bottom };
        DrawTextW(dc, lab, -1, &tr, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    }
    for (int r = 0; r <= 3000; r += 500) {
        int y = cy_of(&p, r);
        MoveToEx(dc, p.left, y, NULL);
        LineTo(dc, p.right, y);
        fmtw(lab, 16, L"%d", r);
        RECT tr = { 0, y - sc(9), p.left - sc(5), y + sc(9) };
        DrawTextW(dc, lab, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    RECT ur = { p.left + sc(4), p.top, p.left + sc(60), p.top + sc(16) };
    DrawTextW(dc, L"rpm", -1, &ur, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, opn);
    DeleteObject(grid);

    /* curve */
    HPEN cpen = CreatePen(PS_SOLID, sc(2), accent);
    opn = SelectObject(dc, cpen);
    if (g.cfg.mode == CL_MODE_MANUAL) {
        int rpm = cl_engine_dial_mode(&g.eng) ? cl_engine_device_rpm(&g.eng) : g.cfg.manual_rpm;
        if (rpm > 0) {
            int y = cy_of(&p, rpm);
            MoveToEx(dc, p.left, y, NULL);
            LineTo(dc, p.right, y);
        }
    } else {
        const cl_curve_t *c = cl_engine_curve(&g.eng);
        if (c->n > 0) {
            MoveToEx(dc, p.left, cy_of(&p, c->rpm[0]), NULL);
            for (int i = 0; i < c->n; i++)
                LineTo(dc, cx_of(&p, c->temp[i]), cy_of(&p, c->rpm[i]));
            LineTo(dc, p.right, cy_of(&p, c->rpm[c->n - 1]));
            /* handles */
            HBRUSH fill = CreateSolidBrush(accent);
            HPEN hp = CreatePen(PS_SOLID, sc(2), accent);
            SelectObject(dc, hp);
            for (int i = 0; i < c->n; i++) {
                int x = cx_of(&p, c->temp[i]), y = cy_of(&p, c->rpm[i]);
                int rad = edit ? ((i == s_cv.drag || i == s_cv.hover) ? sc(6) : sc(5)) : sc(3);
                HGDIOBJ ob = SelectObject(dc, (edit && i != s_cv.drag && i != s_cv.hover) ? GetSysColorBrush(COLOR_WINDOW) : fill);
                Ellipse(dc, x - rad, y - rad, x + rad + 1, y + rad + 1);
                SelectObject(dc, ob);
            }
            SelectObject(dc, cpen);
            DeleteObject(hp);
            DeleteObject(fill);
            if (edit && s_cv.drag >= 0 && s_cv.drag < c->n) {
                WCHAR tip[40];
                fmtw(tip, 40, L"%d" DEG DOT L"%d rpm", c->temp[s_cv.drag], c->rpm[s_cv.drag]);
                int x = cx_of(&p, c->temp[s_cv.drag]), y = cy_of(&p, c->rpm[s_cv.drag]);
                RECT tr = { x - sc(70), y - sc(30), x + sc(70), y - sc(10) };
                if (tr.top < p.top) OffsetRect(&tr, 0, sc(40));
                SetTextColor(dc, RGB(30, 30, 30));
                DrawTextW(dc, tip, -1, &tr, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }
    SelectObject(dc, opn);
    DeleteObject(cpen);

    /* live marker: current input temperature and resulting target */
    double t = g.eng.input;
    if (!isnan(t) && g.cfg.mode != CL_MODE_MANUAL) {
        if (t < AX_T0) t = AX_T0;
        if (t > AX_T1) t = AX_T1;
        HPEN mp = CreatePen(PS_DOT, 1, RGB(214, 84, 30));
        opn = SelectObject(dc, mp);
        int x = cx_of(&p, t);
        MoveToEx(dc, x, p.top, NULL);
        LineTo(dc, x, p.bottom);
        SelectObject(dc, opn);
        DeleteObject(mp);
        if (g.eng.target_rpm > 0 && !isnan(g.eng.anchor)) {
            double ta = g.eng.anchor < AX_T0 ? AX_T0 : (g.eng.anchor > AX_T1 ? AX_T1 : g.eng.anchor);
            int ax = cx_of(&p, ta), ay = cy_of(&p, g.eng.target_rpm);
            HBRUSH mb = CreateSolidBrush(RGB(214, 84, 30));
            HGDIOBJ ob = SelectObject(dc, mb);
            HGDIOBJ op2 = SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, ax - sc(4), ay - sc(4), ax + sc(5), ay + sc(5));
            SelectObject(dc, op2);
            SelectObject(dc, ob);
            DeleteObject(mb);
        }
    }
    HPEN frame = CreatePen(PS_SOLID, 1, RGB(200, 200, 200));
    opn = SelectObject(dc, frame);
    HGDIOBJ obr = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, p.left, p.top, p.right + 1, p.bottom + 1);
    SelectObject(dc, obr);
    SelectObject(dc, opn);
    DeleteObject(frame);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ofont);
    SelectObject(dc, obmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(w, &ps);
}

static void curve_changed(HWND w)
{
    InvalidateRect(w, NULL, FALSE);
    app_config_changed(false);
}

static LRESULT CALLBACK curve_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_PAINT:
        curve_paint(w);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN:
        SetFocus(w);
        if (curve_editable()) {
            s_cv.drag = curve_hit(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (s_cv.drag >= 0) {
                SetCapture(w);
                InvalidateRect(w, NULL, FALSE);
            }
        }
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        cl_curve_t *c = &g.cfg.curve;
        if (s_cv.drag >= 0 && s_cv.drag < c->n && curve_editable()) {
            RECT p;
            curve_plot_rect(w, &p);
            int i = s_cv.drag;
            int t = (int)lround(t_of(&p, x));
            int lo = i > 0 ? c->temp[i - 1] + 1 : CL_TEMP_LO;
            int hi = i < c->n - 1 ? c->temp[i + 1] - 1 : CL_TEMP_HI;
            if (t < lo) t = lo;
            if (t > hi) t = hi;
            int r = (int)lround(r_of(&p, y) / 50.0) * 50;
            if (r < CL_RPM_MIN) r = CL_RPM_MIN;
            if (r > CL_RPM_MAX) r = CL_RPM_MAX;
            if (t != c->temp[i] || r != c->rpm[i]) {
                c->temp[i] = t;
                c->rpm[i] = r;
                curve_changed(w);
            }
        } else if (curve_editable()) {
            int h = curve_hit(w, x, y);
            if (h != s_cv.hover) {
                s_cv.hover = h;
                InvalidateRect(w, NULL, FALSE);
                if (h >= 0) {
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, w, 0 };
                    TrackMouseEvent(&tme);
                }
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (s_cv.hover >= 0) {
            s_cv.hover = -1;
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (s_cv.drag >= 0) {
            s_cv.drag = -1;
            ReleaseCapture();
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (s_cv.drag >= 0) {
            s_cv.drag = -1;
            InvalidateRect(w, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        if (curve_editable() && curve_hit(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) < 0 && g.cfg.curve.n < CL_CURVE_MAX) {
            RECT p;
            curve_plot_rect(w, &p);
            cl_curve_t *c = &g.cfg.curve;
            int t = (int)lround(t_of(&p, GET_X_LPARAM(lp)));
            int r = (int)lround(r_of(&p, GET_Y_LPARAM(lp)) / 50.0) * 50;
            if (t < CL_TEMP_LO || t > CL_TEMP_HI)
                return 0;
            for (int i = 0; i < c->n; i++)
                if (c->temp[i] == t)
                    return 0;
            c->temp[c->n] = t;
            c->rpm[c->n] = r;
            c->n++;
            cl_curve_sanitize(c);
            curve_changed(w);
        }
        return 0;
    case WM_RBUTTONUP:
        if (curve_editable() && g.cfg.curve.n > CL_CURVE_MIN) {
            int i = curve_hit(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (i >= 0) {
                cl_curve_t *c = &g.cfg.curve;
                for (int k = i; k < c->n - 1; k++) {
                    c->temp[k] = c->temp[k + 1];
                    c->rpm[k] = c->rpm[k + 1];
                }
                c->n--;
                c->temp[c->n] = c->rpm[c->n] = 0;
                s_cv.hover = -1;
                curve_changed(w);
            }
        }
        return 0;
    case WM_GETDLGCODE:
        return DLGC_STATIC;
    default:
        break;
    }
    return DefWindowProcW(w, m, wp, lp);
}

/* ------------------------------------------------------ settings window */

static void slider_setup(HWND w, int id, int lo, int hi, int page)
{
    HWND s = GetDlgItem(w, id);
    SendMessageW(s, TBM_SETRANGE, FALSE, MAKELPARAM(lo, hi));
    SendMessageW(s, TBM_SETPAGESIZE, 0, page);
    SendMessageW(s, TBM_SETLINESIZE, 0, 1);
}

static void combo_fill(HWND w, int id, const WCHAR *const *items, int n)
{
    HWND c = GetDlgItem(w, id);
    for (int i = 0; i < n; i++)
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)items[i]);
}

/* Hover text for the preset buttons (the tooltip window is owned by, and destroyed with, w). */
static void add_tooltips(HWND w)
{
    static const struct { int id; const WCHAR *text; } tips[] = {
        { IDC_PRESET_LOW, L"Replace the custom curve with the Auto Low curve (300-1000 rpm, quiet). You can then drag its points." },
        { IDC_PRESET_MED, L"Replace the custom curve with the Auto Medium curve (600-2000 rpm). You can then drag its points." },
        { IDC_PRESET_HIGH, L"Replace the custom curve with the Auto High curve (1000-2800 rpm, strongest cooling). You can then drag its points." },
    };
    HWND tt = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, w, NULL, g.hinst, NULL);
    if (!tt) return;
    SendMessageW(tt, TTM_SETMAXTIPWIDTH, 0, scd(GetDpiForWindow(w), 320));
    for (size_t i = 0; i < sizeof(tips) / sizeof(tips[0]); i++) {
        TTTOOLINFOW ti;
        ZeroMemory(&ti, sizeof(ti));
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = w;
        ti.uId = (UINT_PTR)GetDlgItem(w, tips[i].id);
        ti.lpszText = (LPWSTR)tips[i].text;
        SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

static void enable(HWND w, int id, bool on)
{
    HWND c = GetDlgItem(w, id);
    if (c && (IsWindowEnabled(c) != 0) != on)
        EnableWindow(c, on);
}

static void update_value_labels(void)
{
    WCHAR b[64];
    if (!g.ui) return;
    int rpm = (g.cfg.mode == CL_MODE_MANUAL && g.cfg.manual_dial) ? cl_engine_device_rpm(&g.eng) : g.cfg.manual_rpm;
    if (rpm > 0) fmtw(b, 64, L"%d rpm", rpm);
    else lstrcpyW(b, L"— rpm");
    set_text_if_changed(g.ui, IDC_MAN_VALUE, b);
    fmtw(b, 64, L"Brightness  %d %%", g.cfg.light_bright);
    set_text_if_changed(g.ui, IDC_BRIGHT_LABEL, b);
    fmtw(b, 64, L"Effect speed  %d", g.cfg.light_speed);
    set_text_if_changed(g.ui, IDC_LSPEED_LABEL, b);
}

void ui_sync(void)
{
    HWND w = g.ui;
    if (!w) return;
    s_syncing = true;
    const cl_config_t *c = &g.cfg;
    CheckRadioButton(w, IDC_MODE_LOW, IDC_MODE_CURVE, IDC_MODE_LOW + c->mode);
    SendDlgItemMessageW(w, IDC_MAN_SLIDER, TBM_SETPOS, TRUE, c->manual_rpm / 100);
    CheckDlgButton(w, IDC_MAN_DIAL, c->manual_dial ? BST_CHECKED : BST_UNCHECKED);
    SendDlgItemMessageW(w, IDC_SENSOR, CB_SETCURSEL, (WPARAM)c->sensor, 0);
    CheckDlgButton(w, IDC_HYST, c->hysteresis ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(w, IDC_LIGHT_ON, c->light_on ? BST_CHECKED : BST_UNCHECKED);
    SendDlgItemMessageW(w, IDC_EFFECT, CB_SETCURSEL, (WPARAM)c->light_effect, 0);
    SendDlgItemMessageW(w, IDC_COLOR, CB_SETCURSEL, (WPARAM)c->light_color, 0);
    SendDlgItemMessageW(w, IDC_BRIGHT, TBM_SETPOS, TRUE, c->light_bright);
    SendDlgItemMessageW(w, IDC_LSPEED, TBM_SETPOS, TRUE, c->light_speed);
    CheckDlgButton(w, IDC_POWER, c->power ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(w, IDC_OFF_SLEEP, c->off_on_sleep ? BST_CHECKED : BST_UNCHECKED);

    bool manual = c->mode == CL_MODE_MANUAL, curve = c->mode == CL_MODE_CURVE;
    enable(w, IDC_MAN_SLIDER, manual);
    enable(w, IDC_MAN_LABEL, manual);
    enable(w, IDC_MAN_VALUE, manual);
    enable(w, IDC_MAN_DIAL, manual);
    enable(w, IDC_SENSOR, !manual);
    enable(w, IDC_SENSOR_LABEL, !manual);
    enable(w, IDC_HYST, !manual);
    enable(w, IDC_PRESET_LABEL, curve);
    enable(w, IDC_PRESET_LOW, curve);
    enable(w, IDC_PRESET_MED, curve);
    enable(w, IDC_PRESET_HIGH, curve);
    ShowWindow(GetDlgItem(w, IDC_CURVE_HINT), curve ? SW_SHOWNA : SW_HIDE);
    bool admin = !g.elevated && sensors_pawnio_needs_admin();
    ShowWindow(GetDlgItem(w, IDC_ADMIN), admin ? SW_SHOWNA : SW_HIDE);
#ifdef CL_MOCK
    bool get_sensor = false;
#else
    bool get_sensor = !admin && sensors_cpu_missing() && !sensors_pawnio_installed();
#endif
    ShowWindow(GetDlgItem(w, IDC_GETSENSOR), get_sensor ? SW_SHOWNA : SW_HIDE);
    update_value_labels();
    InvalidateRect(GetDlgItem(w, IDC_CURVE), NULL, FALSE);
    s_syncing = false;
    ui_refresh();
}

static void fmt_temp(WCHAR *b, int cap, const WCHAR *label, double t)
{
    if (isnan(t)) fmtw(b, cap, L"%ls —", label);
    else fmtw(b, cap, L"%ls %.0f" DEG, label, t);
}

void ui_refresh(void)
{
    HWND w = g.ui;
    if (!w) return;
    WCHAR s1[256], s2[256], cpu[48], gpu[48];
    const cl_config_t *c = &g.cfg;
    if (!g.connected) {
        fmtw(s1, 256, L"Cooler not found" DOT L"connect its USB-C data cable to this PC%ls",
             g.mythcool_running ? L" (and close the original Myth.cool app)" : L"");
    } else {
        int rpm = cl_engine_device_rpm(&g.eng);
        WCHAR fan[48];
        if (rpm > 0) fmtw(fan, 48, L"fan %d rpm", rpm);
        else lstrcpyW(fan, L"fan —");
        const WCHAR *state = !c->power ? L"cooler off" : (cl_engine_dial_mode(&g.eng) ? L"Manual (cooler dial)" : app_mode_name(c->mode));
        fmtw(s1, 256, L"Cooler connected" DOT L"%ls" DOT L"%ls%ls", state, fan,
             g.mythcool_running ? DOT L"close the original Myth.cool app to avoid conflicts"
             : g.legacy_running ? DOT L"close the old Cooler Lite (tray icon) to avoid conflicts" : L"");
    }
    fmt_temp(cpu, 48, L"CPU", g.eng.cpu);
    fmt_temp(gpu, 48, L"GPU", g.eng.gpu);
#ifdef CL_MOCK
    const WCHAR *src = L"mock";
#else
    const WCHAR *src = sensors_cpu_source();
    if (sensors_cpu_missing())
        src = sensors_pawnio_needs_admin() ? (g.elevated ? L"PawnIO error" : L"needs admin")
                                           : L"needs the PawnIO driver";
#endif
    if (c->mode == CL_MODE_MANUAL || g.eng.target_rpm <= 0)
        fmtw(s2, 256, L"%ls (%ls)" DOT L"%ls", cpu, src, gpu);
    else
        fmtw(s2, 256, L"%ls (%ls)" DOT L"%ls" DOT L"target %d rpm", cpu, src, gpu, g.eng.target_rpm);
    if (wcscmp(s1, s_last_status[0])) { lstrcpynW(s_last_status[0], s1, 256); SetDlgItemTextW(w, IDC_STATUS1, s1); }
    if (wcscmp(s2, s_last_status[1])) { lstrcpynW(s_last_status[1], s2, 256); SetDlgItemTextW(w, IDC_STATUS2, s2); }
    update_value_labels();
    /* repaint the curve only when its marker moved */
    static double last_in = -1, last_anchor = -1;
    static int last_target = -1;
    double in = isnan(g.eng.input) ? -2 : floor(g.eng.input * 2) / 2;
    double an = isnan(g.eng.anchor) ? -2 : floor(g.eng.anchor * 2) / 2;
    if (in != last_in || an != last_anchor || g.eng.target_rpm != last_target) {
        last_in = in;
        last_anchor = an;
        last_target = g.eng.target_rpm;
        InvalidateRect(GetDlgItem(w, IDC_CURVE), NULL, FALSE);
    }
}

static void on_ui_command(HWND w, int id, int code)
{
    if (s_syncing) return;
    /* combo boxes report CBN_*; everything else here is a button and only acts on a click */
    if (id != IDC_SENSOR && id != IDC_EFFECT && id != IDC_COLOR && code != BN_CLICKED)
        return;
    cl_config_t *c = &g.cfg;
    switch (id) {
    case IDC_MODE_LOW: case IDC_MODE_MED: case IDC_MODE_HIGH: case IDC_MODE_MANUAL: case IDC_MODE_CURVE:
        if (code == BN_CLICKED && IsDlgButtonChecked(w, id) == BST_CHECKED && c->mode != id - IDC_MODE_LOW)
            app_set_mode(id - IDC_MODE_LOW);
        break;
    case IDC_MAN_DIAL:
        c->manual_dial = IsDlgButtonChecked(w, id) == BST_CHECKED;
        app_config_changed(true);
        ui_sync();
        break;
    case IDC_SENSOR:
        if (code == CBN_SELCHANGE) {
            c->sensor = (int)SendDlgItemMessageW(w, id, CB_GETCURSEL, 0, 0);
            app_config_changed(true);
        }
        break;
    case IDC_HYST:
        c->hysteresis = IsDlgButtonChecked(w, id) == BST_CHECKED;
        app_config_changed(true);
        break;
    case IDC_CURVE:
        break;
    case IDC_PRESET_LOW: case IDC_PRESET_MED: case IDC_PRESET_HIGH:
        /* start the custom curve from one of the Auto curves; the user then edits it */
        cl_curve_preset(&c->curve, id - IDC_PRESET_LOW);
        app_config_changed(true);
        app_log(L"Custom curve loaded from the Auto %ls preset",
                id == IDC_PRESET_LOW ? L"Low" : (id == IDC_PRESET_MED ? L"Medium" : L"High"));
        InvalidateRect(GetDlgItem(w, IDC_CURVE), NULL, FALSE);
        break;
    case IDC_LIGHT_ON:
        c->light_on = IsDlgButtonChecked(w, id) == BST_CHECKED;
        app_config_changed(true);
        break;
    case IDC_EFFECT:
        if (code == CBN_SELCHANGE) {
            c->light_effect = (int)SendDlgItemMessageW(w, id, CB_GETCURSEL, 0, 0);
            app_config_changed(true);
        }
        break;
    case IDC_COLOR:
        if (code == CBN_SELCHANGE) {
            c->light_color = (int)SendDlgItemMessageW(w, id, CB_GETCURSEL, 0, 0);
            app_config_changed(true);
        }
        break;
    case IDC_POWER:
        c->power = IsDlgButtonChecked(w, id) == BST_CHECKED;
        app_config_changed(true);
        ui_refresh();
        break;
    case IDC_OFF_SLEEP:
        c->off_on_sleep = IsDlgButtonChecked(w, id) == BST_CHECKED;
        app_config_changed(true);
        break;
    case IDC_AUTOSTART: {
        bool want = IsDlgButtonChecked(w, id) == BST_CHECKED, fallback = false;
        bool ok = autostart_set(w, want, &fallback);
        CheckDlgButton(w, id, autostart_enabled() ? BST_CHECKED : BST_UNCHECKED);
        if (!ok)
            MessageBoxW(w, L"Windows did not accept the change to \"Start with Windows\".", CL_APP_NAME, MB_ICONWARNING);
        else if (want && fallback)
            MessageBoxW(w, L"Updraft will start with Windows without administrator rights.\n\n"
                           L"Everything works, but the CPU temperature needs administrator rights. Allow the "
                           L"prompt next time and Updraft starts with them automatically, without asking again.",
                        CL_APP_NAME, MB_ICONINFORMATION);
        app_log(L"Start with Windows: %ls", !autostart_enabled() ? L"off" : (fallback ? L"Run key" : L"task (administrator)"));
        /* just set up for the first time: switch to the elevated copy now if the CPU sensor needs it */
        if (ok && want && !fallback && !g.elevated && sensors_pawnio_needs_admin())
            app_restart_elevated();
        break;
    }
    case IDC_DIAG:
        diag_show();
        break;
    case IDC_ADMIN:
        app_restart_elevated();
        break;
    case IDC_GETSENSOR:
        if (MessageBoxW(w, L"Windows doesn't give programs the CPU temperature on this PC.\n\n"
                           L"Updraft can read it through PawnIO, a small, free, signed driver "
                           L"(also used by LibreHardwareMonitor and FanControl).\n\n"
                           L"Install PawnIO now? A console window runs \"winget install namazso.PawnIO\" "
                           L"and Windows asks for permission. Updraft picks the driver up within 30 seconds.",
                        CL_APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES)
            app_install_pawnio();
        break;
    default:
        break;
    }
}

static void on_ui_scroll(HWND w, HWND ctl)
{
    if (s_syncing || !ctl) return;
    int id = GetDlgCtrlID(ctl);
    int pos = (int)SendMessageW(ctl, TBM_GETPOS, 0, 0);
    cl_config_t *c = &g.cfg;
    switch (id) {
    case IDC_MAN_SLIDER:
        if (c->manual_rpm == pos * 100 && !c->manual_dial) return;
        c->manual_rpm = pos * 100;
        if (c->manual_dial) { /* moving the slider takes the fan back from the dial */
            c->manual_dial = 0;
            CheckDlgButton(w, IDC_MAN_DIAL, BST_UNCHECKED);
        }
        break;
    case IDC_BRIGHT:
        if (c->light_bright == pos) return;
        c->light_bright = pos;
        break;
    case IDC_LSPEED:
        if (c->light_speed == pos) return;
        c->light_speed = pos;
        break;
    default:
        return;
    }
    update_value_labels();
    app_config_changed(false);
    InvalidateRect(GetDlgItem(w, IDC_CURVE), NULL, FALSE);
}

static LRESULT CALLBACK ui_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE:
        g.ui = w;
        make_fonts(&s_uif, GetDpiForWindow(w), false);
        s_last_status[0][0] = s_last_status[1][0] = 0;
        create_controls(w, k_ui, (int)(sizeof(k_ui) / sizeof(k_ui[0])), &s_uif);
        slider_setup(w, IDC_MAN_SLIDER, CL_RPM_MIN / 100, CL_RPM_MAX / 100, 2);
        slider_setup(w, IDC_BRIGHT, 0, CL_BRIGHT_MAX, 10);
        slider_setup(w, IDC_LSPEED, 0, CL_LSPEED_MAX, 1);
        combo_fill(w, IDC_SENSOR, k_sensors, CL_SENSOR_COUNT);
        combo_fill(w, IDC_EFFECT, k_effects, CL_EFFECT_COUNT);
        combo_fill(w, IDC_COLOR, k_colors, CL_COLOR_COUNT);
        add_tooltips(w);
        CheckDlgButton(w, IDC_AUTOSTART, autostart_enabled() ? BST_CHECKED : BST_UNCHECKED);
        ui_sync();
        return 0;
    case WM_COMMAND:
        on_ui_command(w, LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_HSCROLL:
        on_ui_scroll(w, (HWND)lp);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)wp;
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetTextColor(dc, GetSysColor(IsWindowEnabled((HWND)lp) ? COLOR_WINDOWTEXT : COLOR_GRAYTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_DPICHANGED: {
        make_fonts(&s_uif, HIWORD(wp), false);
        const RECT *r = (const RECT *)lp;
        SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout(w, k_ui, (int)(sizeof(k_ui) / sizeof(k_ui[0])), &s_uif);
        InvalidateRect(w, NULL, TRUE);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_NCDESTROY:
        free_fonts(&s_uif); /* children are destroyed by now */
        break;
    case WM_DESTROY:
        g.ui = NULL;
        s_cv.drag = s_cv.hover = -1;
        app_set_eco();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(w, m, wp, lp);
}

void ui_show(void)
{
    if (g.exiting) return;
    if (g.ui) {
        if (IsIconic(g.ui)) ShowWindow(g.ui, SW_RESTORE);
        SetForegroundWindow(g.ui);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX; /* no WS_CLIPCHILDREN: group boxes are transparent */
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO mi;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    /* created on the target monitor so WM_CREATE already sees its DPI */
    HWND w = CreateWindowExW(0, CL_UI_CLASS, CL_APP_NAME, style, mi.rcWork.left, mi.rcWork.top, 100, 100, NULL, NULL,
                             g.hinst, NULL);
    if (!w) return;
    place_window(w, UI_W, UI_H, style, 0);
    app_set_eco();
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    if (!g.connected) /* user is looking: try right away */
        PostMessageW(g.main, WM_TIMER, TIMER_CONNECT, 0);
}

/* ---------------------------------------------------- diagnostics window */

static const ctl_t k_diag[] = {
    { IDC_DIAG_TEXT, L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER | WS_TABSTOP, 10, 10, 700, 430 },
    { IDC_DIAG_RESCAN, BTN, L"Rescan", BS_PUSHBUTTON | WS_TABSTOP, 10, 450, 100, 28 },
    { IDC_DIAG_FORGET, BTN, L"Forget cooler", BS_PUSHBUTTON | WS_TABSTOP, 116, 450, 110, 28 },
    { IDC_DIAG_INFO, BTN, L"Read device info", BS_PUSHBUTTON | WS_TABSTOP, 232, 450, 130, 28 },
    { IDC_DIAG_CAL, BTN, L"Learn dial range", BS_PUSHBUTTON | WS_TABSTOP, 368, 450, 150, 28 },
    { IDC_DIAG_COPY, BTN, L"Copy all", BS_PUSHBUTTON | WS_TABSTOP, 610, 450, 100, 28 },
};
#define DIAG_W 720
#define DIAG_H 488

static int s_cal_prev_mode = -1, s_cal_prev_dial;

static void hexline(WCHAR *b, int cap, const uint8_t *p, int n)
{
    int o = 0;
    b[0] = 0;
    for (int i = 0; i < n && o + 4 < cap; i++)
        o += wsprintfW(b + o, L"%02X ", p[i]);
}

static int append(WCHAR *buf, int cap, int len, const WCHAR *fmt, ...)
{
    if (len >= cap - 1) return len;
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(buf + len, (size_t)(cap - len), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= cap - len) {
        buf[cap - 1] = 0;
        return cap - 1;
    }
    return len + n;
}

/* reply = a state reply from the cooler (byte0 0x80 = app control); otherwise a command we sent */
static int describe_state(WCHAR *buf, int cap, int len, const WCHAR *title, const uint8_t raw[CL_PKT_LEN], bool reply)
{
    WCHAR hx[40], pw[16], col[16];
    const cl_proto_t *p = &g.cfg.proto;
    hexline(hx, 40, raw, CL_PKT_LEN);
    cl_state_t s;
    if (!cl_decode(raw, &s))
        return append(buf, cap, len, L"%ls %ls (bad checksum)\r\n", title, hx);
    bool app = reply ? cl_reports_software(raw) : raw[0] == (uint8_t)p->mode_sw;
    if (s.on_off == p->power_on) lstrcpyW(pw, L"on");
    else if (s.on_off == p->power_off) lstrcpyW(pw, L"off");
    else fmtw(pw, 16, L"?%u", s.on_off);
    fmtw(col, 16, L"?%u", s.light_color);
    for (int i = 0; i < CL_COLOR_COUNT; i++)
        if (p->color_base + p->color_code[i] == s.light_color) { lstrcpynW(col, k_colors[i], 16); break; }
    return append(buf, cap, len, L"%ls %ls -> %ls speed=%u (~%d rpm) power=%ls lights=%ls effect=%u color=%ls light speed=%u brightness=%u\r\n",
                  title, hx, app ? L"app control" : L"dial control", s.speed, cl_raw_to_rpm(p, s.speed), pw,
                  s.light_on == p->light_on_bit ? L"on" : L"off", s.light_mode, col, s.light_speed, s.light_power);
}

static void diag_build(WCHAR *b, int cap)
{
    int n = 0;
    const cl_config_t *c = &g.cfg;
    n = append(b, cap, n, L"Updraft %ls%ls\r\nSettings file: %ls\r\n\r\n", CL_APP_VERSION,
               g.elevated ? L" (running as administrator)" : L"", g.cfg_path);
    n = append(b, cap, n, L"[Cooler]\r\n");
    if (g.connected) {
        const cl_hid_info_t *i = &g.dev.info;
        n = append(b, cap, n, L"Connected: %04X:%04X  version %04X  usage page %04X usage %04X\r\nReports: input %u, output %u, feature %u bytes\r\nPath: %ls\r\n",
                   i->vid, i->pid, i->version, i->usage_page, i->usage, i->in_len, i->out_len, i->feat_len, i->path);
        n = append(b, cap, n, L"Answers state query: %ls\r\n", g.dev.probe_ok ? L"yes" : L"no");
    } else {
        n = append(b, cap, n, L"Not connected. Looking for %ls\r\n", (c->vid || c->pid) ? L"the remembered cooler (use Forget cooler to auto-detect)" : L"any compatible cooler");
    }
    if (c->vid || c->pid)
        n = append(b, cap, n, L"Remembered cooler: %04X:%04X\r\n", c->vid, c->pid);
    if (g.eng.have_read) n = describe_state(b, cap, n, L"Last read:", g.eng.read_raw, true);
    if (g.eng.have_sent) n = describe_state(b, cap, n, L"Last sent:", g.eng.sent_raw, false);
    n = append(b, cap, n, L"Read-back mirrors commands: %ls   App control confirmed: %ls   Bad replies in a row: %d\r\n",
               g.eng.echo > 0 ? L"yes" : (g.eng.echo < 0 ? L"no" : L"not yet"), g.eng.sw_confirmed ? L"yes" : L"not yet", g.eng.bad_reads);
    n = append(b, cap, n, L"Commands sent: %u   Polls: %u   Failures: %u\r\n", g.sends, g.polls, g.failures);
    if (g.info_valid) {
        WCHAR hx[200], asc[70];
        n = describe_state(b, cap, n, L"Info reply:", g.info_reply, true);
        hexline(hx, 200, g.info_payload, g.info_len);
        int k = 0;
        for (int i = 0; i < g.info_len && k < 69; i++)
            asc[k++] = (g.info_payload[i] >= 32 && g.info_payload[i] < 127) ? (WCHAR)g.info_payload[i] : L'.';
        asc[k] = 0;
        n = append(b, cap, n, L"Info payload (%d bytes): %ls\r\n  text: %ls\r\n", g.info_len, hx, asc);
    }
    if (g.mythcool_running)
        n = append(b, cap, n, L"WARNING: the original Myth.cool USB service is running and may fight over the cooler.\r\n");

    n = append(b, cap, n, L"\r\n[Protocol values]  (edit the [protocol] section of the settings file)\r\n");
    n = append(b, cap, n, L"control app=%d dial=%d   speed raw %d..%d = %d..%d rpm   effect base %d   power on=%d off=%d\r\n"
                          L"lights on bit=%d   color codes (red green blue purple orange) %d %d %d %d %d, base %d\r\n",
               c->proto.mode_sw, c->proto.mode_hw, c->proto.raw_min, c->proto.raw_max, CL_RPM_MIN, CL_RPM_MAX,
               c->proto.effect_base, c->proto.power_on, c->proto.power_off, c->proto.light_on_bit,
               c->proto.color_code[0], c->proto.color_code[1], c->proto.color_code[2], c->proto.color_code[3],
               c->proto.color_code[4], c->proto.color_base);
    if (g.eng.calibrating)
        n = append(b, cap, n, L"Learning dial range: lowest %d, highest %d so far. Turn the dial fully down and fully up, then press Save.\r\n",
                   g.eng.cal_min, g.eng.cal_max);

    n = append(b, cap, n, L"\r\n[Temperatures]\r\n");
    WCHAR t1[40], t2[40];
    fmt_temp(t1, 40, L"CPU", g.eng.cpu);
    fmt_temp(t2, 40, L"GPU", g.eng.gpu);
#ifdef CL_MOCK
    n = append(b, cap, n, L"%ls via mock\r\n%ls via mock\r\n", t1, t2);
#else
    n = append(b, cap, n, L"%ls via %ls\r\n%ls via %ls\r\n", t1, sensors_cpu_source(), t2, sensors_gpu_source());
    n = append(b, cap, n, L"PawnIO driver: %ls\r\n", sensors_pawnio_installed()
                   ? (sensors_pawnio_needs_admin() ? L"installed, needs administrator rights" : L"installed")
                   : (sensors_cpu_missing()
                          ? L"not installed - needed for CPU temperature on this PC (Get CPU sensor button, or https://pawnio.eu)"
                          : L"not installed (optional: https://pawnio.eu for exact CPU temperature)"));
#endif
    if (c->mode != CL_MODE_MANUAL)
        n = append(b, cap, n, L"Fan input %.1f" DEG L"   smoothed %.1f   held at %.1f   target %d rpm%ls\r\n",
                   isnan(g.eng.input) ? 0.0 : g.eng.input, isnan(g.eng.ema) ? 0.0 : g.eng.ema,
                   isnan(g.eng.anchor) ? 0.0 : g.eng.anchor, g.eng.target_rpm,
                   g.eng.no_temp_ticks >= CL_FAILSAFE_TICKS ? L"  (no sensor: running at the curve maximum)" : L"");

    if (g.hidlist_valid) {
        n = append(b, cap, n, L"\r\n[HID devices at last rescan: %d]\r\n", g.nhid);
        for (int i = 0; i < g.nhid; i++) {
            const cl_hid_info_t *h = &g.hidlist[i];
            n = append(b, cap, n, L"%04X:%04X  page %04X usage %04X  in %u out %u feature %u%ls\r\n", h->vid, h->pid,
                       h->usage_page, h->usage, h->in_len, h->out_len, h->feat_len,
                       cl_autodetect_match(h->vid, h->usage_page, h->feat_len) ? L"  <- cooler"
                       : (h->usage_page >= 0xFF00 && h->feat_len == CL_PKT_LEN + 1)
                           ? L"  <- same report shape (use it by setting vid/pid in [device])" : L"");
        }
    }
    n = append(b, cap, n, L"\r\n[Log]\r\n");
    for (int i = 0; i < g.log_count; i++)
        n = append(b, cap, n, L"%ls\r\n", g.log[(g.log_head + i) % LOG_LINES]);
}

static WCHAR s_diag_buf[16384];

void diag_refresh(void)
{
    if (!g.diag) return;
    HWND e = GetDlgItem(g.diag, IDC_DIAG_TEXT);
    DWORD s0 = 0, s1 = 0;
    SendMessageW(e, EM_GETSEL, (WPARAM)&s0, (LPARAM)&s1);
    if (s0 != s1) return; /* user is selecting text: don't disturb */
    static WCHAR next[16384];
    diag_build(next, 16384);
    if (wcscmp(next, s_diag_buf) == 0) return;
    lstrcpynW(s_diag_buf, next, 16384);
    int first = (int)SendMessageW(e, EM_GETFIRSTVISIBLELINE, 0, 0);
    SendMessageW(e, WM_SETREDRAW, FALSE, 0);
    SetWindowTextW(e, s_diag_buf);
    SendMessageW(e, EM_LINESCROLL, 0, first);
    SendMessageW(e, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(e, NULL, TRUE);
    SetDlgItemTextW(g.diag, IDC_DIAG_CAL, g.eng.calibrating ? L"Save dial range" : L"Learn dial range");
}

static void copy_to_clipboard(HWND w, const WCHAR *text)
{
    size_t bytes = (wcslen(text) + 1) * sizeof(WCHAR);
    if (!OpenClipboard(w)) return;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hg) {
        void *p = GlobalLock(hg);
        if (p) {
            memcpy(p, text, bytes);
            GlobalUnlock(hg);
            if (!SetClipboardData(CF_UNICODETEXT, hg))
                GlobalFree(hg);
        } else {
            GlobalFree(hg);
        }
    }
    CloseClipboard();
}


static LRESULT CALLBACK diag_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE:
        g.diag = w;
        make_fonts(&s_dgf, GetDpiForWindow(w), true);
        create_controls(w, k_diag, (int)(sizeof(k_diag) / sizeof(k_diag[0])), &s_dgf);
        SendDlgItemMessageW(w, IDC_DIAG_TEXT, EM_SETLIMITTEXT, 0, 0);
        s_diag_buf[0] = 0;
        if (!g.hidlist_valid) {
            g.nhid = hid_list(g.hidlist, MAX_HID_LIST);
            g.hidlist_valid = true;
        }
        diag_refresh();
        return 0;
    case WM_COMMAND:
        /* only our buttons; the edit box's own EN_* notifications (sent when its text is
         * replaced) must not trigger a refresh, or refresh -> EN_CHANGE -> refresh ... */
        if (HIWORD(wp) != BN_CLICKED || LOWORD(wp) == IDC_DIAG_TEXT)
            return 0;
        switch (LOWORD(wp)) {
        case IDC_DIAG_RESCAN: app_rescan(false); break;
        case IDC_DIAG_FORGET: app_rescan(true); break;
        case IDC_DIAG_INFO: app_read_info(); break;
        case IDC_DIAG_CAL:
            if (!g.eng.calibrating) {
                s_cal_prev_mode = g.cfg.mode;
                s_cal_prev_dial = g.cfg.manual_dial;
                g.cfg.mode = CL_MODE_MANUAL; /* hand the fan to the dial while learning */
                g.cfg.manual_dial = 1;
                app_config_changed(true);
                ui_sync();
                cl_engine_cal_start(&g.eng);
                app_log(L"Learning dial range: turn the cooler dial fully down and fully up");
            } else {
                bool ok = cl_engine_cal_finish(&g.eng);
                if (ok)
                    app_log(L"Dial range saved: raw %d..%d = %d..%d rpm", g.eng.cal_min, g.eng.cal_max, CL_RPM_MIN, CL_RPM_MAX);
                else if (g.eng.cal_min < 0)
                    app_log(L"Dial range not saved: no reply from the cooler while learning");
                else if (g.eng.cal_min == g.eng.cal_max)
                    app_log(L"Dial range not saved: the cooler kept reporting %d while learning (was the dial turned?)",
                            g.eng.cal_min);
                else
                    app_log(L"Dial range not saved: only %d..%d seen - turn the dial fully down and fully up",
                            g.eng.cal_min, g.eng.cal_max);
                if (s_cal_prev_mode >= 0) {
                    g.cfg.mode = s_cal_prev_mode;
                    g.cfg.manual_dial = s_cal_prev_dial;
                    s_cal_prev_mode = -1;
                }
                app_config_changed(true);
                ui_sync();
            }
            break;
        case IDC_DIAG_COPY: {
            static WCHAR all[16384];
            diag_build(all, 16384);
            copy_to_clipboard(w, all);
            break;
        }
        default: break;
        }
        s_diag_buf[0] = 0; /* force refresh */
        diag_refresh();
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_DPICHANGED: {
        make_fonts(&s_dgf, HIWORD(wp), true);
        const RECT *r = (const RECT *)lp;
        SetWindowPos(w, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout(w, k_diag, (int)(sizeof(k_diag) / sizeof(k_diag[0])), &s_dgf);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        if (g.eng.calibrating) { /* closed mid-way: abandon and restore the mode */
            g.eng.calibrating = false;
            if (s_cal_prev_mode >= 0) {
                g.cfg.mode = s_cal_prev_mode;
                g.cfg.manual_dial = s_cal_prev_dial;
                s_cal_prev_mode = -1;
                app_config_changed(true);
                ui_sync();
            }
        }
        g.diag = NULL;
        app_set_eco();
        return 0;
    case WM_NCDESTROY:
        free_fonts(&s_dgf);
        break;
    default:
        break;
    }
    return DefWindowProcW(w, m, wp, lp);
}

void diag_show(void)
{
    if (g.exiting) return;
    if (g.diag) {
        SetForegroundWindow(g.diag);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO mi;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    HWND w = CreateWindowExW(0, CL_DIAG_CLASS, L"Updraft – Diagnostics", style, mi.rcWork.left, mi.rcWork.top,
                             100, 100, NULL, NULL, g.hinst, NULL);
    if (!w) return;
    place_window(w, DIAG_W, DIAG_H, style, 0);
    app_set_eco();
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
}

/* ---------------------------------------------------------------- tray */

static void tray_text(WCHAR *tip, int cap)
{
    if (!g.connected) {
        fmtw(tip, cap, L"Updraft\nCooler not connected");
        return;
    }
    WCHAR cpu[32], gpu[32];
    fmt_temp(cpu, 32, L"CPU", g.eng.cpu);
    fmt_temp(gpu, 32, L"GPU", g.eng.gpu);
    int rpm = cl_engine_device_rpm(&g.eng);
    const WCHAR *mode = !g.cfg.power ? L"Cooler off" : (cl_engine_dial_mode(&g.eng) ? L"Manual (dial)" : app_mode_name(g.cfg.mode));
    if (rpm > 0)
        fmtw(tip, cap, L"Updraft\n%ls" DOT L"%d rpm\n%ls" DOT L"%ls", mode, rpm, cpu, gpu);
    else
        fmtw(tip, cap, L"Updraft\n%ls\n%ls" DOT L"%ls", mode, cpu, gpu);
}

static void tray_fill(NOTIFYICONDATAW *nid)
{
    ZeroMemory(nid, sizeof(*nid));
    nid->cbSize = sizeof(*nid);
    nid->hWnd = g.main;
    nid->uID = 1;
}

void tray_add(void)
{
    if (g.tray_added) return;
    NOTIFYICONDATAW nid;
    tray_fill(&nid);
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = g.connected ? g.ico_on : g.ico_off;
    tray_text(nid.szTip, 128);
    lstrcpynW(g.tip, nid.szTip, 128);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
        g.tray_added = true;
    }
}

void tray_remove(void)
{
    if (!g.tray_added) return;
    NOTIFYICONDATAW nid;
    tray_fill(&nid);
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g.tray_added = false;
}

/* force = connection/mode/power changed. Temperature-only text is refreshed lazily
 * when the pointer hovers the icon (tray_hover), so idle ticks cost no shell traffic. */
void tray_update(bool force)
{
    ULONGLONG now = GetTickCount64();
    if (!g.tray_added) { /* the shell was not ready (early at logon): retry */
        if (force || now - g.tip_time >= 10000) {
            g.tip_time = now;
            tray_add();
        }
        return;
    }
    if (!force)
        return;
    NOTIFYICONDATAW nid;
    tray_fill(&nid);
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = g.connected ? g.ico_on : g.ico_off;
    tray_text(nid.szTip, 128);
    if (Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        lstrcpynW(g.tip, nid.szTip, 128);
        g.tip_time = now;
    }
}

static void tray_hover(void)
{
    ULONGLONG now = GetTickCount64();
    if (now - g.tip_time < 1000) return;
    WCHAR tip[128];
    tray_text(tip, 128);
    g.tip_time = now;
    if (wcscmp(tip, g.tip) == 0) return;
    NOTIFYICONDATAW nid;
    tray_fill(&nid);
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    lstrcpynW(nid.szTip, tip, 128);
    if (Shell_NotifyIconW(NIM_MODIFY, &nid))
        lstrcpynW(g.tip, tip, 128);
}

static void tray_menu(int x, int y)
{
    HMENU m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING, IDM_OPEN, L"Open Updraft");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    for (int i = 0; i < CL_MODE_COUNT; i++)
        AppendMenuW(m, MF_STRING | (g.cfg.mode == i ? MF_CHECKED : 0), IDM_MODE_BASE + (UINT)i, app_mode_name(i));
    CheckMenuRadioItem(m, IDM_MODE_BASE, IDM_MODE_BASE + CL_MODE_COUNT - 1, IDM_MODE_BASE + (UINT)g.cfg.mode, MF_BYCOMMAND);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g.cfg.light_on ? MF_CHECKED : 0), IDM_LIGHTS, L"Lights");
    AppendMenuW(m, MF_STRING | (g.cfg.power ? MF_CHECKED : 0), IDM_POWER, L"Cooler power");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit");
    SetMenuDefaultItem(m, IDM_OPEN, FALSE);
    SetForegroundWindow(g.main);
    UINT flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
    flags |= GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    int cmd = TrackPopupMenuEx(m, flags, x, y, g.main, NULL);
    PostMessageW(g.main, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd)
        SendMessageW(g.main, WM_COMMAND, (WPARAM)cmd, 0);
}

void tray_event(WPARAM wp, LPARAM lp)
{
    switch (LOWORD(lp)) {
    case NIN_SELECT:
    case NIN_KEYSELECT:
    case WM_LBUTTONDBLCLK:
        ui_show();
        break;
    case WM_CONTEXTMENU:
        tray_menu(GET_X_LPARAM(wp), GET_Y_LPARAM(wp));
        break;
    case WM_MOUSEMOVE:
        tray_hover();
        break;
    default:
        break;
    }
}

/* -------------------------------------------------------------- classes */

bool ui_register(HINSTANCE hi)
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.hInstance = hi;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    wc.lpfnWndProc = ui_proc;
    wc.lpszClassName = CL_UI_CLASS;
    if (!RegisterClassExW(&wc)) return false;
    wc.lpfnWndProc = diag_proc;
    wc.lpszClassName = CL_DIAG_CLASS;
    if (!RegisterClassExW(&wc)) return false;
    wc.style = CS_DBLCLKS;
    wc.hIcon = wc.hIconSm = NULL;
    wc.lpfnWndProc = curve_proc;
    wc.lpszClassName = CL_CURVE_CLASS;
    return RegisterClassExW(&wc) != 0;
}
