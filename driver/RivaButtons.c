/* Redmi 5A (riva) buttons, reported through Virtual HID, polled.
 * Volume Up  : GPIO91, active low.
 * Volume Down: PMIC PON real-time status bit 1.   Power: bit 0.
 * The PMIC is only READ, through the SPMI arbiter's observer channel (arbiter v2/v3). */
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <ntstrsafe.h>

#define GPIO91_PHYS 0x0105B000
#define CORE_PHYS   0x0200F000
#define OBS_PHYS    0x02C00000
#define PON_RT_STS  0x0810      /* SID 0 */
#define KEYS 3                  /* 0 = vol up, 1 = vol down, 2 = power */

typedef struct { PULONG Regs; VHFHANDLE Vhf; WDFTIMER Timer; PUCHAR Core; PUCHAR Obs; UCHAR Last[KEYS], Sent[KEYS]; BOOLEAN Armed[KEYS]; volatile LONG Stop; } CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CTX, Ctx)

static UCHAR Desc[] = {
  0x05,0x0C, 0x09,0x01, 0xA1,0x01, 0x85,0x01, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x02,
  0x09,0xE9, 0x09,0xEA, 0x81,0x02, 0x95,0x06, 0x81,0x03, 0xC0,
  0x05,0x01, 0x09,0x80, 0xA1,0x01, 0x85,0x02, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x01,
  0x09,0x81, 0x81,0x02, 0x95,0x07, 0x81,0x03, 0xC0 };

static VOID Log(const char *fmt, ...)
{
    char s[160]; va_list a; UNICODE_STRING n; OBJECT_ATTRIBUTES o; IO_STATUS_BLOCK io; HANDLE h; size_t len;
    va_start(a, fmt); RtlStringCbVPrintfA(s, sizeof(s), fmt, a); va_end(a);
    RtlStringCbLengthA(s, sizeof(s), &len);
    RtlInitUnicodeString(&n, L"\\??\\C:\\RivaButtonsDiag.txt");
    InitializeObjectAttributes(&o, &n, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &o, &io, NULL, FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        ZwWriteFile(h, NULL, NULL, NULL, &io, s, (ULONG)len, NULL, NULL);
        ZwFlushBuffersFile(h, &io); ZwClose(h);   /* keep the last step if Windows crashes */
    }
}

static PUCHAR Map(ULONG phys, SIZE_T len)
{
    PHYSICAL_ADDRESS pa; pa.QuadPart = phys;
    return (PUCHAR)MmMapIoSpaceEx(pa, len, PAGE_READWRITE | PAGE_NOCACHE);
}

/* one-byte extended long read on the observer channel */
static BOOLEAN PmicRead(CTX *c, USHORT addr, UCHAR *val)
{
    ULONG st, i;
    WRITE_REGISTER_ULONG((PULONG)c->Obs, (1u << 27) | ((ULONG)(addr & 0xFF) << 4));
    for (i = 0; i < 1000; i++) {
        st = READ_REGISTER_ULONG((PULONG)(c->Obs + 0x08));
        if (st & 0xE) return FALSE;          /* failure, denied or dropped */
        if (st & 1) { *val = (UCHAR)READ_REGISTER_ULONG((PULONG)(c->Obs + 0x18)); return TRUE; }
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

/* find the PMIC's PON peripheral; on any failure Volume Up still works */
static VOID PmicOpen(CTX *c)
{
    ULONG ver, n, r; UCHAR v;
    if (c->Obs || !c->Core) return;
    Log("step: read arbiter version\r\n");
    ver = READ_REGISTER_ULONG((PULONG)c->Core);
    Log("arbiter version 0x%08X\r\n", ver);
    if (ver < 0x20010000 || ver >= 0x50000000) return;
    for (n = 0; n < 512; n++) {
        r = READ_REGISTER_ULONG((PULONG)(c->Core + 0x800 + 4 * n));
        if (r && ((r >> 8) & 0xFFF) == (PON_RT_STS >> 8)) break;
    }
    Log("PON apid=%u\r\n", n);
    if (n >= 256) return;                    /* observer region is 0x800000 */
    c->Obs = Map(OBS_PHYS + 0x8000 * n, 0x20);
    if (!c->Obs) return;
    Log("step: first PMIC read\r\n");
    if (PmicRead(c, PON_RT_STS, &v)) Log("PON status 0x%02X\r\n", v);
    else { Log("PMIC read refused\r\n"); MmUnmapIoSpace(c->Obs, 0x20); c->Obs = NULL; }
}

static VOID Key(CTX *c, int k, UCHAR down)
{
    UCHAR r[2], bits; HID_XFER_PACKET x;
    if (down != c->Last[k]) { c->Last[k] = down; return; }   /* two equal samples = debounced */
    if (!down) c->Armed[k] = TRUE;           /* ignore a key that reads pressed from the start */
    if (!c->Armed[k] || down == c->Sent[k]) return;
    c->Sent[k] = down;
    bits = (k == 2) ? down : (UCHAR)(c->Sent[0] | (c->Sent[1] << 1));
    r[0] = (k == 2) ? 2 : 1; r[1] = bits;
    x.reportBuffer = r; x.reportBufferLen = sizeof(r); x.reportId = r[0];
    VhfReadReportSubmit(c->Vhf, &x);
}

static VOID Poll(WDFTIMER timer)
{
    CTX *c = Ctx(WdfTimerGetParentObject(timer));
    UCHAR v;
    Key(c, 0, (READ_REGISTER_ULONG(c->Regs + 1) & 1) ? 0 : 1);
    if (c->Obs && PmicRead(c, PON_RT_STS, &v)) {
        Key(c, 1, (v >> 1) & 1);
        Key(c, 2, v & 1);
    }
    if (!c->Stop) WdfTimerStart(timer, WDF_REL_TIMEOUT_IN_MS(20));
}

static NTSTATUS Prepare(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST tr)
{
    CTX *c = Ctx(dev); ULONG i; UNREFERENCED_PARAMETER(raw);
    for (i = 0; i < WdfCmResourceListGetCount(tr); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(tr, i);
        if (!d || d->Type != CmResourceTypeMemory) continue;
        if (d->u.Memory.Start.QuadPart == GPIO91_PHYS) c->Regs = (PULONG)Map(GPIO91_PHYS, 8);
        if (d->u.Memory.Start.QuadPart == CORE_PHYS) c->Core = Map(CORE_PHYS, 0x1000);
    }
    Log("map gpio=%u arbiter=%u\r\n", c->Regs != NULL, c->Core != NULL);
    return c->Regs ? STATUS_SUCCESS : STATUS_DEVICE_CONFIGURATION_ERROR;
}

static NTSTATUS Release(WDFDEVICE dev, WDFCMRESLIST tr)
{
    CTX *c = Ctx(dev); UNREFERENCED_PARAMETER(tr);
    if (c->Regs) MmUnmapIoSpace(c->Regs, 8);
    if (c->Core) MmUnmapIoSpace(c->Core, 0x1000);
    if (c->Obs) MmUnmapIoSpace(c->Obs, 0x20);
    c->Regs = NULL; c->Core = NULL; c->Obs = NULL; return STATUS_SUCCESS;
}

static NTSTATUS D0Entry(WDFDEVICE dev, WDF_POWER_DEVICE_STATE prev)
{
    CTX *c = Ctx(dev); ULONG cfg = READ_REGISTER_ULONG(c->Regs); UNREFERENCED_PARAMETER(prev);
    Log("gpio91 cfg=0x%08X io=0x%08X\r\n", cfg, READ_REGISTER_ULONG(c->Regs + 1));
    /* must already be a GPIO input; do not reconfigure anything else */
    if (((cfg >> 2) & 0xF) != 0 || (cfg & (1 << 9))) return STATUS_DEVICE_CONFIGURATION_ERROR;
    if ((cfg & 3) != 3) WRITE_REGISTER_ULONG(c->Regs, cfg | 3);   /* pull-up, as Android does */
    PmicOpen(c);
    c->Stop = 0;
    RtlZeroMemory(c->Armed, sizeof(c->Armed)); RtlZeroMemory(c->Last, sizeof(c->Last)); RtlZeroMemory(c->Sent, sizeof(c->Sent));
    WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(100));
    return STATUS_SUCCESS;
}

static NTSTATUS D0Exit(WDFDEVICE dev, WDF_POWER_DEVICE_STATE next)
{
    UNREFERENCED_PARAMETER(next); Ctx(dev)->Stop = 1; WdfTimerStop(Ctx(dev)->Timer, TRUE); return STATUS_SUCCESS;
}

static VOID Cleanup(WDFOBJECT o)
{
    CTX *c = Ctx(o); if (c->Vhf) VhfDelete(c->Vhf, TRUE);
}

static NTSTATUS DeviceAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp; WDF_OBJECT_ATTRIBUTES a; WDF_TIMER_CONFIG t; VHF_CONFIG v; WDFDEVICE dev; CTX *c; NTSTATUS s;
    UNREFERENCED_PARAMETER(drv);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = Prepare; pnp.EvtDeviceReleaseHardware = Release;
    pnp.EvtDeviceD0Entry = D0Entry; pnp.EvtDeviceD0Exit = D0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, CTX); a.EvtCleanupCallback = Cleanup;
    s = WdfDeviceCreate(&init, &a, &dev); if (!NT_SUCCESS(s)) return s;
    c = Ctx(dev);
    WDF_TIMER_CONFIG_INIT(&t, Poll); t.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&a); a.ParentObject = dev; a.ExecutionLevel = WdfExecutionLevelPassive;
    s = WdfTimerCreate(&t, &a, &c->Timer); if (!NT_SUCCESS(s)) return s;
    VHF_CONFIG_INIT(&v, WdfDeviceWdmGetDeviceObject(dev), sizeof(Desc), Desc);
    s = VhfCreate(&v, &c->Vhf); Log("VhfCreate 0x%08X\r\n", s); if (!NT_SUCCESS(s)) return s;
    s = VhfStart(c->Vhf); Log("VhfStart 0x%08X\r\n", s);
    return s;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT obj, PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG cfg; Log("DriverEntry\r\n"); WDF_DRIVER_CONFIG_INIT(&cfg, DeviceAdd);
    return WdfDriverCreate(obj, path, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
