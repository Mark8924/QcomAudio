/*
 * WinQcomAudio.c - Qualcomm SM8550 ADSP AudioReach SPF + WCD9380 +
 * 6x Cirrus Logic CS35L43 Smart Amp Audio Driver for Xiaomi Pad 6S Pro (sheng).
 */
#include "win_nt_min.h"
#include "sm8550_mmio.h"

#define SHENG_NUM_SPEAKERS      6U  /* cs35l43: tll, tlh, trl, bll, blh, brl */

typedef struct _AUDIO_STATE {
    ULONG sample_rate;
    ULONG channels;
    ULONG spf_ready;
    ULONG speaker_count;
} AUDIO_STATE;

static AUDIO_STATE g_Audio = { 48000, 2, 0, SHENG_NUM_SPEAKERS };

static NTSTATUS AudioDispatch(PDEVICE_OBJECT Dev, PIRP Irp) {
    (void)Dev;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    ULONG_PTR info = 0;
    if (sl->MajorFunction == IRP_MJ_DEVICE_CONTROL &&
        sl->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(AUDIO_STATE) &&
        Irp->AssociatedIrp.SystemBuffer) {
        *(AUDIO_STATE *)Irp->AssociatedIrp.SystemBuffer = g_Audio;
        info = sizeof(AUDIO_STATE);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static VOID AudioUnload(PDRIVER_OBJECT DriverObject) { (void)DriverObject; }

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    DriverObject->DriverUnload = AudioUnload;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) DriverObject->MajorFunction[i] = AudioDispatch;
    return STATUS_SUCCESS;
}
