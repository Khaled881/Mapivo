#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

/* Debug log next to the game exe; silent unless MAPIVO_LOG is present. */
static void DiLog(const char *fmt, ...)
{
    static int on = -1;
    char path[MAX_PATH], *s;
    if (on < 0)
    {
        DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
        on = 0;
        if (n)
        {
            s = strrchr(path, '\\');
            if (s)
            {
                lstrcpyA(s + 1, "mapivo-hook.log");
                on = 1;
            }
        }
    }
    if (!on) return;
    {
        char line[512];
        va_list ap;
        va_start(ap, fmt);
        wvsprintfA(line, fmt, ap);
        va_end(ap);
        HANDLE h = CreateFileA("mapivo-hook.log", FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD w;
            WriteFile(h, line, lstrlenA(line), &w, NULL);
            WriteFile(h, "\r\n", 2, &w, NULL);
            CloseHandle(h);
        }
    }
}

typedef HRESULT (WINAPI *CREATE8)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
typedef BOOL (WINAPI *EI8CB)(const void*, void*);
typedef HRESULT (STDMETHODCALLTYPE *ENUMFN)(void*, DWORD, EI8CB, void*, DWORD);
typedef HRESULT (STDMETHODCALLTYPE *CREATEDEVFN)(void*, const GUID*, void**, void*);

static HMODULE RealModule(void)
{
    static HMODULE m;
    if (!m)
    {
        char sys[MAX_PATH], path[MAX_PATH];
        if (GetSystemDirectoryA(sys, MAX_PATH))
        {
            wsprintfA(path, "%s\\dinput8.dll", sys);
            m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
    }
    return m;
}

/* ---------------- config ----------------
   mapivo.ini next to the exe:
     N.src=xK        -> slot N is an XInput pad; expose one virtual DirectInput
                        gamepad for it (fed from XInput index K).
     N.src=jVVVV_PPPP -> real DirectInput pad that must stay visible (kept).
   All other real game controllers are hidden so the game does not see the
   XInput pad twice (once native DirectInput, once our virtual one).        */
static int g_ready, g_active, g_haveX;
static int g_xi[4] = { -1, -1, -1, -1 };
static unsigned g_keepVid[8], g_keepPid[8];
static int g_keepN;

static void AddKeep(unsigned vid, unsigned pid)
{
    if (g_keepN < 8) { g_keepVid[g_keepN] = vid; g_keepPid[g_keepN] = pid; g_keepN++; }
}

static void ParseConfig(char *buf, const char *hostFile);

static void LoadConfig(void)
{
    if (g_ready) return;
    g_ready = 1;
    char exe[MAX_PATH], *slash;
    if (!GetModuleFileNameA(NULL, exe, MAX_PATH)) return;
    slash = strrchr(exe, '\\');
    if (!slash) return;
    char hostFile[MAX_PATH];
    lstrcpynA(hostFile, slash + 1, sizeof hostFile);
    wsprintfA(slash, "\\mapivo.ini");
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) return;

    HANDLE h = CreateFileA(exe, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    char buf[4096] = { 0 };
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD rd = 0;
    ReadFile(h, buf, sizeof(buf) - 1, &rd, NULL);
    CloseHandle(h);

    ParseConfig(buf, hostFile);
}

static void ParseConfig(char *buf, const char *hostFile)
{
    char host[MAX_PATH] = { 0 };
    char *line = buf;
    g_xi[0] = g_xi[1] = g_xi[2] = g_xi[3] = -1;
    g_haveX = 0;
    g_keepN = 0;
    while (line && *line)
    {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (strncmp(line, "host=", 5) == 0)
        {
            char *v = line + 5;
            while (*v == ' ' || *v == '\t') v++;
            lstrcpynA(host, v, sizeof host);
            char *e = host + lstrlenA(host);
            while (e > host && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        }
        else if (line[0] >= '0' && line[0] <= '3')
        {
            int slot = line[0] - '0';
            char *p = strstr(line, ".src=");
            if (p)
            {
                p += 5;
                if (p[0] == 'x' && p[1] >= '0' && p[1] <= '3')
                {
                    g_xi[slot] = p[1] - '0';
                    g_haveX = 1;
                }
                else if (p[0] == 'j')
                {
                    unsigned vid = 0, pid = 0;
                    if (sscanf(p + 1, "%x_%x", &vid, &pid) == 2)
                        AddKeep(vid, pid);
                }
            }
        }
        line = next;
    }
    if (!host[0]) g_active = 1;
    else g_active = (lstrcmpiA(host, hostFile) == 0);
}

/* ---------------- virtual pad ---------------- */
static const GUID GUID_Pad[4] = {
    { 0x4D415030, 0x0001, 0x0001, { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x11 } },
    { 0x4D415030, 0x0001, 0x0001, { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x12 } },
    { 0x4D415030, 0x0001, 0x0001, { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x13 } },
    { 0x4D415030, 0x0001, 0x0001, { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x14 } }
};
/* One entry per mapivo.ini slot: virtual GUID or a kept real pad's product
   GUID (hid-equivalent) plus its instance GUID for CreateDevice lookup. */
typedef struct { GUID guid; GUID real; int isReal; int xi; } PadEnt;
static PadEnt padEnt[4];
static int g_entN;

static void AddEnt(const GUID *g, int xi)
{
    if (g_entN < 4) { padEnt[g_entN].guid = *g; padEnt[g_entN].isReal = 0;
                      padEnt[g_entN].xi = xi; g_entN++; }
}
static void AddRealEnt(const GUID *prod, const GUID *inst)
{
    if (g_entN < 4) { padEnt[g_entN].guid = *prod; padEnt[g_entN].real = *inst;
                      padEnt[g_entN].isReal = 1; padEnt[g_entN].xi = -1; g_entN++; }
}
static PadEnt *FindEnt(const GUID *g)
{
    int i;
    for (i = 0; i < g_entN; i++)
        if (memcmp(g, &padEnt[i].guid, sizeof(GUID)) == 0) return &padEnt[i];
    return NULL;
}

typedef struct { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; } XPAD;
typedef struct { DWORD dwPacketNumber; XPAD Gamepad; } XSTATE;
typedef struct { WORD wLeftMotorSpeed, wRightMotorSpeed; } XVIB;
typedef DWORD (WINAPI *XIGETSTATE)(DWORD, XSTATE*);
typedef DWORD (WINAPI *XISETSTATE)(DWORD, XVIB*);

static XIGETSTATE g_xiGet;
static XISETSTATE g_xiSet;
static void LoadXInput(void)
{
    if (g_xiGet) return;
    HMODULE m = LoadLibraryA("xinput1_4.dll");
    if (!m) m = LoadLibraryA("xinput1_3.dll");
    if (!m) return;
    g_xiGet = (XIGETSTATE)GetProcAddress(m, "XInputGetState");
    g_xiSet = (XISETSTATE)GetProcAddress(m, "XInputSetState");
}

typedef struct { void **vtbl; LONG ref; int xi; DWORD fmtSize; int acquired; GUID guid; } FakeDev;
typedef struct { void **vtbl; LONG ref; FakeDev *dev; LONG magnitude; DWORD flags; } FakeEffect;

#define DI_OK 0
#define DIERR_NOTACQUIRED 0x8007001CL
#define DIERR_INVALIDPARAM 0x80070057L
#define DIERR_DEVICENOTREG 0x80040154L
#define DIENUM_CONTINUE 0
#define DIENUM_STOP 1
#define DEV_TYPE 0x0215u /* DI8DEVTYPE_GAMEPAD | (DI8DEVTYPEGAMEPAD_STANDARD<<8) */
/* dwDevType low byte is either a device CLASS or a device TYPE. Callers pass
   DI8DEVCLASS_GAMECTRL (4) when they want "all game controllers", or a full
   DI8DEVTYPE_* (>= 0x14) / "any" (0). Both must be honoured, otherwise a
   class-4 enumeration gets zero pads (the Cars/Blur crash). */
#define IS_GAMECTRL(dt) (((dt) & 0xffu) == 0x04u || ((dt) & 0xffu) >= 0x14u)
#define WANT_GAMECTRL(dt) ((dt) == 0u || ((dt) & 0xffu) == 0x04u || ((dt) & 0xffu) >= 0x14u)
#define DIINST_SIZE 1100 /* sizeof(DIDEVICEINSTANCEW) with DX8 tail fields */

static HRESULT __stdcall Fd_QueryInterface(void *self, const GUID *iid, void **out)
{ (void)iid; if (out) *out = self; return DI_OK; }
static ULONG __stdcall Fd_AddRef(void *self) { return ++((FakeDev*)self)->ref; }
static ULONG __stdcall Fd_Release(void *self) { FakeDev *d = self; if (d->ref > 0) d->ref--; if (d->ref == 0) HeapFree(GetProcessHeap(), 0, d); return 0; }

static HRESULT __stdcall Fd_GetCapabilities(void *self, void *caps)
{
    (void)self;
    if (!caps) return DIERR_INVALIDPARAM;
    DWORD *c = caps;
    DWORD sz = c[0];
    memset(c, 0, sz);
    c[0] = sz;
    c[1] = 0x1 | 0x2 | 0x4 | 0x100; /* ATTACHED|POLLED|EMULATED|FORCEFEEDBACK */
    c[2] = DEV_TYPE;
    c[3] = 6;   /* axes   */
    c[4] = 32;  /* buttons*/
    c[5] = 1;   /* POVs   */
    c[6] = 1000;/* dwFFSamplePeriod  (us) */
    c[7] = 0;   /* dwFFMinTimeResolution */
    c[8] = 0;   /* dwFirmwareRevision */
    c[9] = 0;   /* dwHardwareRevision */
    c[10] = 0;  /* dwFFDriverVersion  */
    return DI_OK;
}

static const GUID g_axisGuid[6] = {
    { 0xA36D02E0,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} }, /* X  */
    { 0xA36D02E1,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} }, /* Y  */
    { 0xA36D02E2,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} }, /* Z  */
    { 0xA36D02F4,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} }, /* Rx */
    { 0xA36D02F5,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} }, /* Ry */
    { 0xA36D02E3,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} }  /* Rz */
};
static const GUID g_povGuid = { 0xA36D02F2,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} };
static const GUID g_btnGuid = { 0xA36D02F0,0xC9F3,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00} };
static const GUID g_propRange = { 0x00000004,0x0000,0x0000,{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00} };

#define DIDFT_ABSAXIS  0x00000002
#define DIDFT_PSHBUTTON 0x00000004
#define DIDFT_POV      0x00000010
#define DIDOI_POLLED   0x00008000u
#define DIPH_DEVICE_   0
#define DIPH_BYOFFSET_ 1
#define DIPROP_RANGE_  4

/* offsets in a DIJOYSTATE/DIJOYSTATE2 data block */
static const DWORD g_axisOfs[6] = { 0, 4, 8, 12, 16, 20 };
static const char *g_axisName[6] = { "X Axis", "Y Axis", "Z Axis", "X Rotation",
                                     "Y Rotation", "Z Rotation" };

static DWORD AxisRange(DWORD ofs, LONG *lo, LONG *hi)
{
    if (ofs == 32) { *lo = 0; *hi = 35999; return 1; } /* POV */
    *lo = -32768; *hi = 32767;
    return 1;
}

static HRESULT __stdcall Fd_EnumObjects(void *self, void *cb, void *ref, DWORD flags)
{
    typedef BOOL (WINAPI *OCB)(const void *, void *);
    OCB fn = (OCB)cb;
    int i;
    DWORD all = flags & 0xFF;
    (void)self;
    if (!cb) return DIERR_INVALIDPARAM;
    for (i = 0; i < 39; i++) /* 6 axes + 1 POV + 32 buttons */
    {
        BYTE ob[640];
        DWORD ofs, type, inst;
        const GUID *g;
        char nm[32];
        if (i < 6) { ofs = g_axisOfs[i]; type = DIDFT_ABSAXIS; inst = (DWORD)i;
                     g = &g_axisGuid[i];
                     lstrcpynA(nm, g_axisName[i], sizeof nm); }
        else if (i == 6) { ofs = 32; type = DIDFT_POV; inst = 0;
                           g = &g_povGuid; lstrcpynA(nm, "Hat Switch", sizeof nm); }
        else {
            int k = i - 7, n = 0;
            const char *pre = "Button ";
            while (*pre) nm[n++] = *pre++;
            if (k >= 10) nm[n++] = (char)('0' + k / 10);
            nm[n++] = (char)('0' + k % 10);
            nm[n] = 0;
            ofs = 48 + (DWORD)k; type = DIDFT_PSHBUTTON; inst = (DWORD)k;
            g = &g_btnGuid;
        }
        /* honour the caller's type filter when it asked for one kind */
        if (all && all != DIDFT_ABSAXIS && all != DIDFT_PSHBUTTON && all != DIDFT_POV)
            ; /* unknown filter -> return everything */
        else if (all && all != type) continue;
        memset(ob, 0, sizeof ob);
        ((DWORD*)ob)[0] = 576;
        memcpy(ob + 4, g, sizeof(GUID));
        ((DWORD*)ob)[5] = ofs;             /* dwOfs  */
        ((DWORD*)ob)[6] = type | ((WORD)inst << 8); /* dwType */
        ((DWORD*)ob)[7] = DIDOI_POLLED;    /* dwFlags */
        MultiByteToWideChar(CP_ACP,0,nm,-1,(WCHAR*)(ob+32),260);
        if (fn(ob, ref)) return DI_OK; /* DIENUM_STOP */
    }
    return DI_OK;
}

static HRESULT __stdcall Fd_GetProperty(void *self, const GUID *g, void *hdr)
{
    DWORD *h = hdr;
    DWORD how, obj;
    if (!hdr) return DIERR_INVALIDPARAM;
    how = h[3]; obj = h[2];
    /* DIPROP_RANGE is MAKEDIPROP(4): the GUID* is really the integer 4.
       Never dereference it; compare the value. */
    if ((DWORD)(DWORD_PTR)g == DIPROP_RANGE_ && how == DIPH_BYOFFSET_)
    {
        LONG lo, hi;
        if (AxisRange(obj, &lo, &hi))
        {
            if (h[0] >= 16 + sizeof(LONG)*2) /* DIPROPRANGE = header + lMin + lMax */
            {
                h[4] = (DWORD)lo; h[5] = (DWORD)hi;
                return DI_OK;
            }
        }
    }
    (void)self;
    return DI_OK;
}
static HRESULT __stdcall Fd_SetProperty(void *self, const GUID *g, const void *hdr) { (void)self; (void)g; (void)hdr; return DI_OK; }
static HRESULT __stdcall Fd_Acquire(void *self) { ((FakeDev*)self)->acquired = 1; return DI_OK; }
static HRESULT __stdcall Fd_Unacquire(void *self) { ((FakeDev*)self)->acquired = 0; return DI_OK; }

static DWORD MapPov(WORD b)
{
    int up = (b & 0x0001) != 0, dn = (b & 0x0002) != 0, lf = (b & 0x0004) != 0, rt = (b & 0x0008) != 0;
    if (up && rt) return 4500;
    if (dn && rt) return 13500;
    if (dn && lf) return 22500;
    if (up && lf) return 31500;
    if (up) return 0;
    if (rt) return 9000;
    if (dn) return 18000;
    if (lf) return 27000;
    return 0xFFFFFFFFu; /* centered */
}

static HRESULT __stdcall Fd_GetDeviceState(void *self, DWORD cb, void *data)
{
    FakeDev *d = self;
    if (!data) return DIERR_INVALIDPARAM;
    DWORD sz = cb ? cb : d->fmtSize;
    if (!sz) sz = 272;
    if (sz > 272) sz = 272;
    memset(data, 0, sz);
    LoadXInput();
    XSTATE st;
    if (!g_xiGet || g_xiGet(d->xi, &st) != 0) return DI_OK;
    XPAD *p = &st.Gamepad;
    LONG *ax = data; /* lX,lY,lZ,lRx,lRy,lRz, slider0, slider1 */
    ax[0] = p->sThumbLX;
    ax[1] = p->sThumbLY;
    ax[2] = (LONG)p->bRightTrigger * 128 - 16384; /* Z  = right trigger */
    ax[3] = p->sThumbRX;
    ax[4] = p->sThumbRY;
    ax[5] = (LONG)p->bLeftTrigger * 128 - 16384;   /* Rz = left trigger  */
    DWORD *pov = (DWORD*)((BYTE*)data + 32);
    pov[0] = MapPov(p->wButtons);
    pov[1] = pov[2] = pov[3] = 0xFFFFFFFFu; /* other POVs centered */
    BYTE *btn = (BYTE*)data + 48;
    WORD b = p->wButtons;
    btn[0] = (b & 0x1000) ? 0x80 : 0; /* A     */
    btn[1] = (b & 0x2000) ? 0x80 : 0; /* B     */
    btn[2] = (b & 0x4000) ? 0x80 : 0; /* X     */
    btn[3] = (b & 0x8000) ? 0x80 : 0; /* Y     */
    btn[4] = (b & 0x0100) ? 0x80 : 0; /* LB    */
    btn[5] = (b & 0x0200) ? 0x80 : 0; /* RB    */
    btn[6] = (b & 0x0020) ? 0x80 : 0; /* Back  */
    btn[7] = (b & 0x0010) ? 0x80 : 0; /* Start */
    btn[8] = (b & 0x0040) ? 0x80 : 0; /* L3    */
    btn[9] = (b & 0x0080) ? 0x80 : 0; /* R3    */
    return DI_OK;
}

static HRESULT __stdcall Fd_GetDeviceData(void *self, DWORD cb, void *obj, DWORD *n, DWORD flags)
{ (void)self; (void)cb; (void)obj; (void)flags; if (n) *n = 0; return DI_OK; }
static HRESULT __stdcall Fd_SetDataFormat(void *self, const void *fmt)
{
    if (fmt) ((FakeDev*)self)->fmtSize = *(const DWORD*)((const BYTE*)fmt + 12); /* DIDATAFORMAT.dwDataSize */
    return DI_OK;
}
static HRESULT __stdcall Fd_SetEventNotification(void *self, HANDLE ev) { (void)self; (void)ev; return DI_OK; }
static HRESULT __stdcall Fd_SetCooperativeLevel(void *self, HWND w, DWORD f) { (void)self; (void)w; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_GetObjectInfo(void *self, void *o, DWORD id, DWORD how)
{ (void)self; (void)o; (void)id; (void)how; return DIERR_INVALIDPARAM; }
static HRESULT __stdcall Fd_GetDeviceInfo(void *self, void *info);
static HRESULT __stdcall Fd_RunControlPanel(void *self, HWND w, DWORD f) { (void)self; (void)w; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_Initialize(void *self, HINSTANCE h, DWORD v, const GUID *g)
{ (void)self; (void)h; (void)v; (void)g; return DI_OK; }

static void EffectStop(FakeEffect *e)
{
    if (!e || !e->dev) return;
    LoadXInput();
    if (g_xiSet) { XVIB v = { 0, 0 }; g_xiSet(e->dev->xi, &v); }
}
static void EffectStart(FakeEffect *e)
{
    if (!e || !e->dev) return;
    LoadXInput();
    if (!g_xiSet) return;
    LONG m = e->magnitude; if (m < 0) m = -m;
    if (m > 10000) m = 10000;
    WORD sp = (WORD)((m * 65535L) / 10000L);
    XVIB v = { sp, sp };
    g_xiSet(e->dev->xi, &v);
}

static HRESULT __stdcall Fe_QueryInterface(void *s, const GUID *i, void **o) { (void)i; if (o) *o = s; return DI_OK; }
static ULONG __stdcall Fe_AddRef(void *s) { return ++((FakeEffect*)s)->ref; }
static ULONG __stdcall Fe_Release(void *s) { FakeEffect *e = s; if (e->ref > 0) e->ref--; if (e->ref == 0) HeapFree(GetProcessHeap(), 0, e); return 0; }
static HRESULT __stdcall Fe_Initialize(void *s, HINSTANCE h, DWORD v, const GUID *g) { (void)s; (void)h; (void)v; (void)g; return DI_OK; }
static HRESULT __stdcall Fe_GetEffectGuid(void *s, GUID *g) { (void)s; if (g) memset(g, 0, sizeof *g); return DI_OK; }
static HRESULT __stdcall Fe_GetParameters(void *s, void *p, DWORD f) { (void)s; (void)p; (void)f; return DI_OK; }

#ifdef _WIN64
#define EFF_CB_OFF 64
#define EFF_TP_OFF 72
#else
#define EFF_CB_OFF 44
#define EFF_TP_OFF 48
#endif

static HRESULT __stdcall Fe_SetParameters(void *s, const void *p, DWORD f)
{
    FakeEffect *e = s;
    if (p)
    {
        DWORD cb = *(const DWORD*)((const BYTE*)p + EFF_CB_OFF);
        const void *tp = *(const void* const*)((const BYTE*)p + EFF_TP_OFF);
        if (cb >= 4 && tp) e->magnitude = *(const LONG*)tp;
    }
    (void)f; return DI_OK;
}
static HRESULT __stdcall Fe_Start(void *s, DWORD it, DWORD fl) { (void)it; (void)fl; EffectStart(s); return DI_OK; }
static HRESULT __stdcall Fe_Stop(void *s) { EffectStop(s); return DI_OK; }
static HRESULT __stdcall Fe_GetEffectStatus(void *s, DWORD *st) { (void)s; if (st) *st = 0; return DI_OK; }
static HRESULT __stdcall Fe_Download(void *s) { (void)s; return DI_OK; }
static HRESULT __stdcall Fe_Unload(void *s) { (void)s; return DI_OK; }

static void *g_effVtbl[12];

static HRESULT __stdcall Fd_CreateEffect(void *self, const GUID *g, const void *eff, void **out, void *unk)
{
    (void)g; (void)unk;
    if (!out) return DIERR_INVALIDPARAM;
    FakeEffect *e = (FakeEffect*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FakeEffect));
    if (!e) return 0x8007000EL;
    if (!g_effVtbl[0])
    {
        g_effVtbl[0] = Fe_QueryInterface; g_effVtbl[1] = Fe_AddRef; g_effVtbl[2] = Fe_Release;
        g_effVtbl[3] = Fe_Initialize; g_effVtbl[4] = Fe_GetEffectGuid; g_effVtbl[5] = Fe_GetParameters;
        g_effVtbl[6] = Fe_SetParameters; g_effVtbl[7] = Fe_Start; g_effVtbl[8] = Fe_Stop;
        g_effVtbl[9] = Fe_GetEffectStatus; g_effVtbl[10] = Fe_Download; g_effVtbl[11] = Fe_Unload;
    }
    e->vtbl = g_effVtbl; e->ref = 1; e->dev = self;
    if (eff)
    {
        DWORD cb = *(const DWORD*)((const BYTE*)eff + EFF_CB_OFF);
        const void *tp = *(const void* const*)((const BYTE*)eff + EFF_TP_OFF);
        if (cb >= 4 && tp) e->magnitude = *(const LONG*)tp;
    }
    *out = e;
    return DI_OK;
}

static HRESULT __stdcall Fd_EnumEffects(void *self, void *cb, void *ref, DWORD f) { (void)self; (void)cb; (void)ref; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_GetEffectInfo(void *self, void *info, const GUID *g) { (void)self; (void)info; (void)g; return DIERR_INVALIDPARAM; }
static HRESULT __stdcall Fd_GetForceFeedbackState(void *self, DWORD *st) { (void)self; if (st) *st = 0; return DI_OK; }
static HRESULT __stdcall Fd_SendForceFeedbackCommand(void *self, DWORD c) { (void)self; (void)c; return DI_OK; }
static HRESULT __stdcall Fd_EnumCreatedEffectObjects(void *self, void *cb, void *ref, DWORD f) { (void)self; (void)cb; (void)ref; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_Escape(void *self, void *e) { (void)self; (void)e; return DI_OK; }
static HRESULT __stdcall Fd_Poll(void *self) { (void)self; return DI_OK; }
static HRESULT __stdcall Fd_SendDeviceData(void *self, DWORD cb, void *d, DWORD f) { (void)self; (void)cb; (void)d; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_EnumEffectsInFile(void *self, const char *f, void *cb, void *r, DWORD fl) { (void)self; (void)f; (void)cb; (void)r; (void)fl; return DI_OK; }
static HRESULT __stdcall Fd_WriteEffectToFile(void *self, const char *f, DWORD n, void *e, DWORD fl) { (void)self; (void)f; (void)n; (void)e; (void)fl; return DI_OK; }
static HRESULT __stdcall Fd_BuildActionMap(void *self, void *a, const char *u, DWORD f) { (void)self; (void)a; (void)u; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_SetActionMap(void *self, void *a, const char *u, DWORD f) { (void)self; (void)a; (void)u; (void)f; return DI_OK; }
static HRESULT __stdcall Fd_GetImageInfo(void *self, void *i) { (void)self; (void)i; return DI_OK; }

static void *g_devVtbl[32];

static FakeDev *MakeFakeDev(int xi, const GUID *guid)
{
    if (!g_devVtbl[0])
    {
        g_devVtbl[0] = Fd_QueryInterface; g_devVtbl[1] = Fd_AddRef; g_devVtbl[2] = Fd_Release;
        g_devVtbl[3] = Fd_GetCapabilities; g_devVtbl[4] = Fd_EnumObjects; g_devVtbl[5] = Fd_GetProperty;
        g_devVtbl[6] = Fd_SetProperty; g_devVtbl[7] = Fd_Acquire; g_devVtbl[8] = Fd_Unacquire;
        g_devVtbl[9] = Fd_GetDeviceState; g_devVtbl[10] = Fd_GetDeviceData; g_devVtbl[11] = Fd_SetDataFormat;
        g_devVtbl[12] = Fd_SetEventNotification; g_devVtbl[13] = Fd_SetCooperativeLevel;
        g_devVtbl[14] = Fd_GetObjectInfo; g_devVtbl[15] = Fd_GetDeviceInfo; g_devVtbl[16] = Fd_RunControlPanel;
        g_devVtbl[17] = Fd_Initialize; g_devVtbl[18] = Fd_CreateEffect; g_devVtbl[19] = Fd_EnumEffects;
        g_devVtbl[20] = Fd_GetEffectInfo; g_devVtbl[21] = Fd_GetForceFeedbackState;
        g_devVtbl[22] = Fd_SendForceFeedbackCommand; g_devVtbl[23] = Fd_EnumCreatedEffectObjects;
        g_devVtbl[24] = Fd_Escape; g_devVtbl[25] = Fd_Poll; g_devVtbl[26] = Fd_SendDeviceData;
        g_devVtbl[27] = Fd_EnumEffectsInFile; g_devVtbl[28] = Fd_WriteEffectToFile;
        g_devVtbl[29] = Fd_BuildActionMap; g_devVtbl[30] = Fd_SetActionMap; g_devVtbl[31] = Fd_GetImageInfo;
    }
    FakeDev *d = (FakeDev*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FakeDev));
    if (!d) return NULL;
    d->vtbl = g_devVtbl; d->ref = 1; d->xi = xi; d->fmtSize = 272;
    if (guid) d->guid = *guid;
    return d;
}

static void FillInstanceEx(void *info, const GUID *guid, const WCHAR *inst, const WCHAR *prod)
{
    if (!info) return;
    DWORD *dw = info;
    DWORD size = dw[0];
    memset(info, 0, size > DIINST_SIZE ? DIINST_SIZE : size);
    dw[0] = size;
    memcpy((BYTE*)info + 4, guid, sizeof(GUID));   /* guidInstance */
    memcpy((BYTE*)info + 20, guid, sizeof(GUID));  /* guidProduct  */
    dw[9] = DEV_TYPE;                              /* dwDevType    */
    lstrcpynW((WCHAR*)((BYTE*)info + 40), inst, 260);
    lstrcpynW((WCHAR*)((BYTE*)info + 40 + 520), prod, 260);
}

static HRESULT __stdcall Fd_GetDeviceInfo(void *self, void *info)
{
    FakeDev *d = self;
    FillInstanceEx(info, &d->guid, L"Mapivo Virtual Pad", L"Xbox 360 Controller (Mapivo)");
    return DI_OK;
}

/* ---------------- IDirectInput8 wrapper ---------------- */
static EI8CB g_userCb;
static void *g_userRef;
static int g_stopFlag;
static void *g_origDI[11];

static int IsKept(const GUID *gp)
{
    unsigned vid = (unsigned)((gp->Data1 >> 16) & 0xffff);
    unsigned pid = (unsigned)(gp->Data1 & 0xffff);
    int i;
    for (i = 0; i < g_keepN; i++)
        if (g_keepVid[i] == vid && g_keepPid[i] == pid) return 1;
    return 0;
}

static BOOL WINAPI FilterCb(const void *ddi, void *pvRef)
{
    (void)pvRef;
    if (!g_userCb) return TRUE;
    if (g_active && g_haveX && ddi)
    {
        DWORD dt = ((const DWORD*)ddi)[9]; /* DIDEVICEINSTANCE.dwDevType */
        if (IS_GAMECTRL(dt))
        {
            const GUID *gp = (const GUID*)((const BYTE*)ddi + 20);
            if (!IsKept(gp)) return TRUE; /* hide unreferenced real pad */
        }
    }
    {
        BOOL r = g_userCb(ddi, g_userRef);
        if (r == DIENUM_STOP) g_stopFlag = 1;
        return r;
    }
}

static HRESULT STDMETHODCALLTYPE MyEnumDevices(void *self, DWORD dwDevType,
                                               EI8CB cb, void *pvRef, DWORD dwFlags)
{
    ENUMFN orig = (ENUMFN)g_origDI[4];
    if (!cb) return orig(self, dwDevType, cb, pvRef, dwFlags);
    if (!g_active || !g_haveX) return orig(self, dwDevType, cb, pvRef, dwFlags);

    g_ready = 0;                  /* pick up profile edits without relaunch */
    LoadConfig();
    DiLog("dinput enum devtype %08lx active %d haveX %d", (unsigned long)dwDevType,
          g_active, g_haveX);
    g_userCb = cb;
    g_userRef = pvRef;
    g_stopFlag = 0;
    HRESULT hr = orig(self, dwDevType, FilterCb, pvRef, dwFlags);
    if (g_stopFlag) return hr;

    (void)hr;
    if (WANT_GAMECTRL(dwDevType))
    {
        int slot;
        g_entN = 0;
        for (slot = 0; slot < 4; slot++)
        {
            BYTE info[DIINST_SIZE];
            if (g_xi[slot] < 0) continue;
            memset(info, 0, sizeof info);
            ((DWORD*)info)[0] = sizeof info;
            FillInstanceEx(info, &GUID_Pad[slot], L"Mapivo Virtual Pad",
                           L"Xbox 360 Controller (Mapivo)");
            AddEnt(&GUID_Pad[slot], g_xi[slot]);
            DiLog("dinput enum virtual slot %d -> xi %d", slot, g_xi[slot]);
            if (cb(info, pvRef) == DIENUM_STOP) break;
        }
    }
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE MyCreateDevice(void *self, const GUID *rguid,
                                                void **out, void *unk)
{
    CREATEDEVFN orig = (CREATEDEVFN)g_origDI[3];
    if (g_active && g_haveX && rguid)
    {
        PadEnt *e = FindEnt(rguid);
        int xi = -1;
        if (e && !e->isReal) xi = e->xi;
        else
        {
            int slot;
            for (slot = 0; slot < 4; slot++)
                if (g_xi[slot] >= 0 && memcmp(rguid, &GUID_Pad[slot], sizeof(GUID)) == 0)
                { xi = g_xi[slot]; break; }
        }
        if (xi >= 0)
        {
            FakeDev *d;
            if (!out) return DIERR_INVALIDPARAM;
            d = MakeFakeDev(xi, rguid);
            if (!d) return 0x8007000EL;
            *out = d;
            DiLog("dinput CreateDevice virtual xi %d", xi);
            return DI_OK;
        }
    }
    return orig(self, rguid, out, unk);
}

HRESULT WINAPI DirectInput8Create(HINSTANCE hinst, DWORD version, REFIID iid,
                                  LPVOID *out, LPUNKNOWN unk)
{
    CREATE8 f = NULL;
    HMODULE m = RealModule();
    if (m) f = (CREATE8)GetProcAddress(m, "DirectInput8Create");
    if (!f || !out) { if (out) *out = NULL; return 0x8007007E; }

    HRESULT hr = f(hinst, version, iid, out, unk);
    if (FAILED(hr) || !*out) return hr;

    LoadConfig();
    if (!g_active) return hr;

    {
        void ***obj = (void ***)*out;
        void **vt = *obj;
        if (vt[3] != (void *)MyCreateDevice)
        {
            DWORD old;
            if (g_origDI[0] == NULL) memcpy(g_origDI, vt, sizeof g_origDI);
            if (VirtualProtect(vt, sizeof g_origDI, PAGE_EXECUTE_READWRITE, &old))
            {
                vt[3] = (void *)MyCreateDevice;
                vt[4] = (void *)MyEnumDevices;
                VirtualProtect(vt, sizeof g_origDI, old, &old);
            }
        }
    }
    return hr;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{ (void)clsid; (void)iid; if (out) *out = NULL; return 0x80040111; }

STDAPI DllCanUnloadNow(void) { return 1; }
STDAPI DllRegisterServer(void) { return 0; }
STDAPI DllUnregisterServer(void) { return 0; }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{ (void)inst; (void)reason; (void)reserved; return TRUE; }
