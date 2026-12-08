/*
 * qcom_audio.cpp - Xiaomi Pad 6S Pro (SM8550 / sheng) Native Windows 11 ARM64
 * PortCls WaveRT + Topology Audio Miniport Driver (Zero stdunk / Zero __chkstk)
 */
#define PUT_GUIDS_HERE
#include <portcls.h>
#include "qcom_aud_hw.h"

/* ============================================================================
 * Standalone CUnknownBase (No stdunk.h, no stdunk.lib, no operator delete)
 * ========================================================================== */
inline void *__cdecl operator new(size_t, void *p) noexcept { return p; }
void __cdecl operator delete(void *p) noexcept { if (p) ExFreePoolWithTag(p, QCOM_AUDIO_TAG); }

template <typename TDerived, typename TInterface>
class DECLSPEC_NOVTABLE CUnknownBase : public TInterface {
protected:
    volatile LONG m_RefCount;
    CUnknownBase() : m_RefCount(1) {}
    ~CUnknownBase() {}

public:
    template <typename... TArgs>
    static TDerived *Create(TArgs &&...args) {
        void *mem = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TDerived), QCOM_AUDIO_TAG);
        if (!mem) return NULL;
        return new (mem) TDerived(static_cast<TArgs &&>(args)...);
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return (ULONG)InterlockedIncrement(&m_RefCount);
    }

    STDMETHODIMP_(ULONG) Release() override {
        ULONG rc = (ULONG)InterlockedDecrement(&m_RefCount);
        if (rc == 0) {
            TDerived *self = static_cast<TDerived *>(this);
            self->~TDerived();
            ExFreePoolWithTag(self, QCOM_AUDIO_TAG);
        }
        return rc;
    }

    STDMETHODIMP_(NTSTATUS) QueryInterface(
        _In_         REFIID InterfaceId,
        _COM_Outptr_ PVOID *Interface
    ) override {
        if (!Interface) return STATUS_INVALID_PARAMETER;
        *Interface = NULL;
        if (IsEqualGUIDAligned(InterfaceId, IID_IUnknown) ||
            static_cast<TDerived *>(this)->MatchesIID(InterfaceId)) {
            *Interface = static_cast<TInterface *>(this);
            AddRef();
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;
    }
};

/* ============================================================================
 * Static GUIDs in .rdata (zero dynamic initializers / zero .CRT$XCU)
 * ========================================================================== */
static const GUID g_GuidCatAudio     = { STATIC_KSCATEGORY_AUDIO };
static const GUID g_GuidCatRender    = { STATIC_KSCATEGORY_RENDER };
static const GUID g_GuidCatRealtime  = { STATIC_KSCATEGORY_REALTIME };
static const GUID g_GuidCatTopology  = { STATIC_KSCATEGORY_TOPOLOGY };
static const GUID g_GuidNodeDac         = { STATIC_KSNODETYPE_DAC };
static const GUID g_GuidNodeAdc         = { STATIC_KSNODETYPE_ADC };
static const GUID g_GuidNodeVolume      = { STATIC_KSNODETYPE_VOLUME };
static const GUID g_GuidNodeMute        = { STATIC_KSNODETYPE_MUTE };
static const GUID g_GuidNodeSpeaker     = { STATIC_KSNODETYPE_SPEAKER };
static const GUID g_GuidNodeMicrophone  = { STATIC_KSNODETYPE_MICROPHONE };
static const GUID g_GuidNodeDisplayPort = { STATIC_KSNODETYPE_DISPLAYPORT_INTERFACE };
static const GUID g_GuidPropAudio    = { STATIC_KSPROPSETID_Audio };
static const GUID g_GuidPropJack     = { STATIC_KSPROPSETID_Jack };
static const GUID g_GuidPropTypeGen  = { STATIC_KSPROPTYPESETID_General };
static const GUID g_GuidSubPcm       = { STATIC_KSDATAFORMAT_SUBTYPE_PCM };
static const GUID g_GuidFmtAudio     = { STATIC_KSDATAFORMAT_TYPE_AUDIO };
static const GUID g_GuidSpecWfx      = { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX };
static const GUID g_GuidWildcard     = { 0x00000000, 0x0000, 0x0000, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } };

/* Global hardware engine & chained PortCls PnP/Unload handlers */
static QCOM_AUD_HW      *g_Hw           = NULL;
static PDRIVER_DISPATCH g_PcPnpDispatch = NULL;
static PDRIVER_UNLOAD   g_PcUnload      = NULL;
static LONG             g_RingLogCnt    = 0;
static LONG             g_MiscLogCnt    = 0;

/* ============================================================================
 * WaveRT Stream (IMiniportWaveRTStreamNotification)
 * ========================================================================== */
class CSHENGWaveRTStream : public CUnknownBase<CSHENGWaveRTStream, IMiniportWaveRTStreamNotification> {
private:
    QCOM_AUD_HW        *m_Hw;
    PPORTWAVERTSTREAM  m_PortStream;
    PMDL               m_BufferMdl;
    PVOID              m_BufferVa;
    ULONGLONG          m_BufferPa;
    ULONG              m_BufferSize;
    ULONG              m_AllocSize;
    ULONG              m_FifoBytes;
    KSSTATE            m_State;

public:
    CSHENGWaveRTStream(QCOM_AUD_HW *hw, PPORTWAVERTSTREAM portStream)
        : m_Hw(hw), m_PortStream(portStream), m_BufferMdl(NULL), m_BufferVa(NULL),
          m_BufferPa(0), m_BufferSize(0), m_AllocSize(0), m_FifoBytes(QCOMAUD_HW_FIFO_BYTES),
          m_State(KSSTATE_STOP) {
        if (m_PortStream) m_PortStream->AddRef();
    }

#ifndef QCOMAUD_VERBOSE_LOG
#define QCOMAUD_VERBOSE_LOG 0
#endif

    ~CSHENGWaveRTStream() {
#if QCOMAUD_VERBOSE_LOG
        if (InterlockedIncrement(&g_MiscLogCnt) <= 40) {
            QcomAudLogFmt("[RT] ~Stream this=%p\r\n", this);
            QcomAudLogFlush();
        }
#endif
        CleanupBuffer();
        if (m_PortStream) {
            m_PortStream->Release();
            m_PortStream = NULL;
        }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStream) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStreamNotification);
    }

    VOID CleanupBuffer() {
        if (m_Hw) {
            QcomAudHwDetachRing(m_Hw);
        }
        if (m_BufferVa && m_BufferMdl && m_PortStream) {
            m_PortStream->UnmapAllocatedPages(m_BufferVa, m_BufferMdl);
            m_BufferVa = NULL;
        }
        if (m_BufferMdl && m_PortStream) {
            m_PortStream->FreePagesFromMdl(m_BufferMdl);
            m_BufferMdl = NULL;
        }
        m_BufferPa   = 0;
        m_BufferSize = 0;
        m_AllocSize  = 0;
    }

    NTSTATUS AllocateRingCommon(
        ULONG                NotificationCount,
        ULONG                RequestedSize,
        PMDL                *AudioBufferMdl,
        ULONG               *ActualSize,
        ULONG               *OffsetFromFirstPage,
        MEMORY_CACHING_TYPE *CacheType
    ) {
        if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType || !m_PortStream || !m_Hw) {
            return STATUS_INVALID_PARAMETER;
        }
        *AudioBufferMdl      = NULL;
        *ActualSize          = 0;
        *OffsetFromFirstPage = 0;
        *CacheType           = MmNonCached;

        CleanupBuffer();

        ULONG nCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
        if (nCount > 8U) nCount = 8U;

        /* Align ActualSize to a multiple of (nCount * 5ms = nCount * 960B), minimum 1920B (10ms), max 61440B */
        ULONG gran = nCount * QCOMAUD_5MS_BYTES;
        ULONG sz   = RequestedSize;
        if (sz < 2U * QCOMAUD_5MS_BYTES) sz = 2U * QCOMAUD_5MS_BYTES;
        sz = ((sz + gran - 1U) / gran) * gran;
        if (sz > 32U * QCOMAUD_10MS_BYTES) sz = (32U * QCOMAUD_10MS_BYTES / gran) * gran;
        if (sz < gran) sz = gran;

        ULONG allocSz = (sz + 0xFFFU) & ~0xFFFU;
        PHYSICAL_ADDRESS lo, hi;
        lo.QuadPart = 0;
        hi.QuadPart = 0xFFFFFFFFULL;

        /* CPortPinWaveRT::AllocateContiguousPagesForMdl allocates MmNonCached pages in PFN database */
        PMDL mdl = m_PortStream->AllocateContiguousPagesForMdl(lo, hi, allocSz);
        if (!mdl) {
            QcomAudLogFmt("[RT] AllocateContiguousPagesForMdl(%u) failed\r\n", allocSz);
            QcomAudLogFlush();
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        PVOID va = m_PortStream->MapAllocatedPages(mdl, MmNonCached);
        if (!va) {
            QcomAudLogFmt("[RT] MapAllocatedPages(MmNonCached) failed\r\n");
            QcomAudLogFlush();
            m_PortStream->FreePagesFromMdl(mdl);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        RtlZeroMemory(va, allocSz);
        ULONGLONG basePa = (ULONGLONG)m_PortStream->GetPhysicalPageAddress(mdl, 0).QuadPart;
        if (basePa == 0ULL || (basePa + allocSz) > 0x100000000ULL) {
            QcomAudLogFmt("[RT] Contiguous PA out of 32-bit range: 0x%llx\r\n", basePa);
            QcomAudLogFlush();
            m_PortStream->UnmapAllocatedPages(va, mdl);
            m_PortStream->FreePagesFromMdl(mdl);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        m_BufferMdl  = mdl;
        m_BufferVa   = va;
        m_BufferPa   = basePa;
        m_BufferSize = sz;
        m_AllocSize  = allocSz;

        NTSTATUS st = QcomAudHwAttachRing(m_Hw, va, basePa, sz, allocSz, nCount, &m_FifoBytes);
        if (!NT_SUCCESS(st)) {
            CleanupBuffer();
            return st;
        }

        *AudioBufferMdl      = mdl;
        *ActualSize          = sz;
        *OffsetFromFirstPage = 0U;
        *CacheType           = MmNonCached;
#if QCOMAUD_VERBOSE_LOG
        if (InterlockedIncrement(&g_RingLogCnt) <= 12) {
            QcomAudLogFmt("[RT] AllocRing ok n=%u req=%u sz=%u alloc=%u mdl=%p pa=0x%llx cache=%d\r\n",
                         nCount, RequestedSize, sz, allocSz, mdl, basePa, (int)*CacheType);
            QcomAudLogFlush();
        }
#endif
        return STATUS_SUCCESS;
    }

    IMP_IMiniportWaveRTStream;
    IMP_IMiniportWaveRTStreamNotification;
};

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::SetFormat(_In_ PKSDATAFORMAT DataFormat) {
    if (!DataFormat || DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) {
        return STATUS_INVALID_PARAMETER;
    }
    const WAVEFORMATEX *wfx = &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx;
    if (wfx->nChannels != QCOMAUD_CHANNELS ||
        wfx->nSamplesPerSec != QCOMAUD_SAMPLE_RATE ||
        wfx->wBitsPerSample != QCOMAUD_BITS_PER_SAMPLE) {
        return STATUS_NO_MATCH;
    }
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::SetState(_In_ KSSTATE State) {
#if QCOMAUD_VERBOSE_LOG
    QcomAudLogFmt("[RT] SetState %d -> %d\r\n", (int)m_State, (int)State);
#endif
    NTSTATUS st = STATUS_SUCCESS;
    if (State == KSSTATE_RUN) {
        if (m_State != KSSTATE_RUN) {
            st = QcomAudHwStartStream(m_Hw);
        }
    } else if (State == KSSTATE_PAUSE) {
        if (m_State == KSSTATE_RUN) {
            QcomAudHwStopStream(m_Hw, FALSE);
        }
    } else if (State == KSSTATE_STOP || State == KSSTATE_ACQUIRE) {
        if (m_State == KSSTATE_RUN || m_State == KSSTATE_PAUSE) {
            QcomAudHwStopStream(m_Hw, (State == KSSTATE_STOP) ? TRUE : FALSE);
        } else if (State == KSSTATE_STOP) {
            QcomAudHwStopStream(m_Hw, TRUE);
        }
    }
    if (NT_SUCCESS(st)) {
        m_State = State;
    }
    return st;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::GetPosition(_Out_ PKSAUDIO_POSITION Position) {
    if (!Position || !m_Hw) return STATUS_INVALID_PARAMETER;
    QcomAudHwGetPosition(m_Hw, &Position->PlayOffset, &Position->WriteOffset);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::AllocateAudioBuffer(
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType
) {
    return AllocateRingCommon(2U, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CSHENGWaveRTStream::FreeAudioBuffer(
    _In_opt_ PMDL  AudioBufferMdl,
    _In_     ULONG BufferSize
) {
    UNREFERENCED_PARAMETER(AudioBufferMdl);
    UNREFERENCED_PARAMETER(BufferSize);
    CleanupBuffer();
}

STDMETHODIMP_(VOID) CSHENGWaveRTStream::GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY *hwLatency) {
#if QCOMAUD_VERBOSE_LOG
    if (InterlockedIncrement(&g_MiscLogCnt) <= 40) {
        QcomAudLogFmt("[RT] GetHWLatency fifo=%u\r\n", m_FifoBytes);
        QcomAudLogFlush();
    }
#endif
    if (!hwLatency) return;
    hwLatency->FifoSize     = m_FifoBytes;
    hwLatency->ChipsetDelay = 0U;
    hwLatency->CodecDelay   = 0U;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
#if QCOMAUD_VERBOSE_LOG
    if (InterlockedIncrement(&g_MiscLogCnt) <= 40) {
        QcomAudLogFmt("[RT] GetPositionRegister -> NOT_SUPPORTED\r\n");
        QcomAudLogFlush();
    }
#endif
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
#if QCOMAUD_VERBOSE_LOG
    if (InterlockedIncrement(&g_MiscLogCnt) <= 40) {
        QcomAudLogFmt("[RT] GetClockRegister -> NOT_SUPPORTED\r\n");
        QcomAudLogFlush();
    }
#endif
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::AllocateBufferWithNotification(
    _In_  ULONG                NotificationCount,
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType
) {
    return AllocateRingCommon(NotificationCount, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CSHENGWaveRTStream::FreeBufferWithNotification(
    _In_ PMDL  AudioBufferMdl,
    _In_ ULONG BufferSize
) {
#if QCOMAUD_VERBOSE_LOG
    if (InterlockedIncrement(&g_RingLogCnt) <= 12) {
        QcomAudLogFmt("[RT] FreeBufferWithNotification mdl=%p sz=%u\r\n", AudioBufferMdl, BufferSize);
        QcomAudLogFlush();
    }
#endif
    UNREFERENCED_PARAMETER(AudioBufferMdl);
    UNREFERENCED_PARAMETER(BufferSize);
    CleanupBuffer();
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::RegisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
#if QCOMAUD_VERBOSE_LOG
    QcomAudLogFmt("[RT] RegisterNotificationEvent(%p)\r\n", NotificationEvent);
    QcomAudLogFlush();
#endif
    return QcomAudHwRegisterEvent(m_Hw, NotificationEvent);
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTStream::UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
#if QCOMAUD_VERBOSE_LOG
    QcomAudLogFmt("[RT] UnregisterNotificationEvent(%p)\r\n", NotificationEvent);
    QcomAudLogFlush();
#endif
    return QcomAudHwUnregisterEvent(m_Hw, NotificationEvent);
}

/* ============================================================================
 * WaveRT Miniport Descriptor & Implementation (IMiniportWaveRT)
 * ========================================================================== */
static KSDATARANGE_AUDIO g_WavePinDataRangePcm = {
    {
        sizeof(KSDATARANGE_AUDIO),
        0,
        0,
        0,
        { STATIC_KSDATAFORMAT_TYPE_AUDIO },
        { STATIC_KSDATAFORMAT_SUBTYPE_PCM },
        { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX }
    },
    QCOMAUD_CHANNELS,         /* MaximumChannels */
    QCOMAUD_BITS_PER_SAMPLE,  /* MinimumBitsPerSample */
    QCOMAUD_BITS_PER_SAMPLE,  /* MaximumBitsPerSample */
    QCOMAUD_SAMPLE_RATE,      /* MinimumSampleFrequency */
    QCOMAUD_SAMPLE_RATE       /* MaximumSampleFrequency */
};

static PKSDATARANGE g_WaveHostPinRanges[] = {
    (PKSDATARANGE)&g_WavePinDataRangePcm
};

static KSDATARANGE g_AnalogBridgeRange = {
    sizeof(KSDATARANGE),
    0,
    0,
    0,
    { STATIC_KSDATAFORMAT_TYPE_AUDIO },
    { STATIC_KSDATAFORMAT_SUBTYPE_ANALOG },
    { STATIC_KSDATAFORMAT_SPECIFIER_NONE }
};

static PKSDATARANGE g_AnalogBridgeRanges[] = {
    &g_AnalogBridgeRange
};

static const PCPIN_DESCRIPTOR g_WavePins[] = {
    /* Pin 0: WaveRT Host Render Sink */
    {
        1, 1, 0,
        NULL,
        {
            0, NULL,
            0, NULL,
            RTL_NUMBER_OF(g_WaveHostPinRanges), g_WaveHostPinRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_SINK,
            &g_GuidCatAudio,
            NULL,
            0
        }
    },
    /* Pin 1: WaveRT Bridge Out -> Topology Bridge In */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL,
            0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &g_GuidCatAudio,
            NULL,
            0
        }
    }
};

static const PCNODE_DESCRIPTOR g_WaveNodes[] = {
    { 0, NULL, &g_GuidNodeDac, NULL }
};

static const PCCONNECTION_DESCRIPTOR g_WaveConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};

static const GUID g_WaveCategories[] = {
    { STATIC_KSCATEGORY_AUDIO },
    { STATIC_KSCATEGORY_RENDER },
    { STATIC_KSCATEGORY_REALTIME }
};

static PCFILTER_DESCRIPTOR g_WaveFilterDesc = {
    0,
    NULL,
    sizeof(PCPIN_DESCRIPTOR),
    RTL_NUMBER_OF(g_WavePins),
    g_WavePins,
    sizeof(PCNODE_DESCRIPTOR),
    RTL_NUMBER_OF(g_WaveNodes),
    g_WaveNodes,
    RTL_NUMBER_OF(g_WaveConnections),
    g_WaveConnections,
    RTL_NUMBER_OF(g_WaveCategories),
    g_WaveCategories
};

class CSHENGWaveRTMiniport : public CUnknownBase<CSHENGWaveRTMiniport, IMiniportWaveRT> {
private:
    QCOM_AUD_HW *m_Hw;
    PPORTWAVERT m_Port;

public:
    explicit CSHENGWaveRTMiniport(QCOM_AUD_HW *hw) : m_Hw(hw), m_Port(NULL) {}
    ~CSHENGWaveRTMiniport() {
        if (m_Port) { m_Port->Release(); m_Port = NULL; }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRT);
    }

    IMP_IMiniportWaveRT;
};

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTMiniport::Init(
    _In_ PUNKNOWN      UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTWAVERT   Port
) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTMiniport::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_WaveFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTMiniport::DataRangeIntersection(
    _In_  ULONG        PinId,
    _In_  PKSDATARANGE DataRange,
    _In_  PKSDATARANGE MatchingDataRange,
    _In_  ULONG        OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG       ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(MatchingDataRange);
    if (!DataRange || !ResultantFormatLength || PinId != 0U) {
        return STATUS_NOT_IMPLEMENTED;
    }
    if ((!IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidFmtAudio) &&
         !IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidWildcard)) ||
        (!IsEqualGUIDAligned(DataRange->SubFormat, g_GuidSubPcm) &&
         !IsEqualGUIDAligned(DataRange->SubFormat, g_GuidWildcard)) ||
        DataRange->FormatSize < sizeof(KSDATARANGE_AUDIO)) {
        return STATUS_NO_MATCH;
    }

    const KSDATARANGE_AUDIO *ar = (const KSDATARANGE_AUDIO *)DataRange;
    if (ar->MaximumChannels < QCOMAUD_CHANNELS ||
        ar->MinimumBitsPerSample > QCOMAUD_BITS_PER_SAMPLE || ar->MaximumBitsPerSample < QCOMAUD_BITS_PER_SAMPLE ||
        ar->MinimumSampleFrequency > QCOMAUD_SAMPLE_RATE   || ar->MaximumSampleFrequency < QCOMAUD_SAMPLE_RATE) {
        return STATUS_NO_MATCH;
    }

    const ULONG needSize = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
    *ResultantFormatLength = needSize;
#if QCOMAUD_VERBOSE_LOG
    if (InterlockedIncrement(&g_MiscLogCnt) <= 40) {
        QcomAudLogFmt("[RT] DataRangeIntersection outLen=%u ch=%u hz=%u..%u bits=%u..%u\r\n",
                     OutputBufferLength, ar->MaximumChannels,
                     ar->MinimumSampleFrequency, ar->MaximumSampleFrequency,
                     ar->MinimumBitsPerSample, ar->MaximumBitsPerSample);
        QcomAudLogFlush();
    }
#endif
    if (OutputBufferLength == 0U) {
        return STATUS_BUFFER_OVERFLOW;
    }
    if (OutputBufferLength < needSize || !ResultantFormat) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    KSDATAFORMAT_WAVEFORMATEXTENSIBLE *out = (KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)ResultantFormat;
    RtlZeroMemory(out, needSize);
    out->DataFormat.FormatSize                  = needSize;
    out->DataFormat.MajorFormat                 = g_GuidFmtAudio;
    out->DataFormat.SubFormat                   = g_GuidSubPcm;
    out->DataFormat.Specifier                   = g_GuidSpecWfx;
    out->DataFormat.SampleSize                  = QCOMAUD_BLOCK_ALIGN;
    out->WaveFormatExt.Format.wFormatTag        = WAVE_FORMAT_EXTENSIBLE;
    out->WaveFormatExt.Format.nChannels         = QCOMAUD_CHANNELS;
    out->WaveFormatExt.Format.nSamplesPerSec    = QCOMAUD_SAMPLE_RATE;
    out->WaveFormatExt.Format.wBitsPerSample    = QCOMAUD_BITS_PER_SAMPLE;
    out->WaveFormatExt.Format.nBlockAlign       = QCOMAUD_BLOCK_ALIGN;
    out->WaveFormatExt.Format.nAvgBytesPerSec   = QCOMAUD_AVG_BYTES_PER_SEC;
    out->WaveFormatExt.Format.cbSize            = 22U;
    out->WaveFormatExt.Samples.wValidBitsPerSample = QCOMAUD_BITS_PER_SAMPLE;
    out->WaveFormatExt.dwChannelMask            = KSAUDIO_SPEAKER_STEREO;
    out->WaveFormatExt.SubFormat                = g_GuidSubPcm;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTMiniport::GetDeviceDescription(_Out_ PDEVICE_DESCRIPTION DeviceDescription) {
    UNREFERENCED_PARAMETER(DeviceDescription);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CSHENGWaveRTMiniport::NewStream(
    _Out_ PMINIPORTWAVERTSTREAM *Stream,
    _In_  PPORTWAVERTSTREAM      PortStream,
    _In_  ULONG                  Pin,
    _In_  BOOLEAN                Capture,
    _In_  PKSDATAFORMAT          DataFormat
) {
    if (!Stream || !PortStream || Pin != 0U || Capture) {
        return STATUS_INVALID_PARAMETER;
    }
    *Stream = NULL;

    CSHENGWaveRTStream *s = CSHENGWaveRTStream::Create(m_Hw, PortStream);
    if (!s) return STATUS_INSUFFICIENT_RESOURCES;

    NTSTATUS st = s->SetFormat(DataFormat);
#if QCOMAUD_VERBOSE_LOG
    if (InterlockedIncrement(&g_MiscLogCnt) <= 40) {
        const WAVEFORMATEX *w = (DataFormat && DataFormat->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEX))
            ? &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx : NULL;
        QcomAudLogFmt("[RT] NewStream s=%p fmtSz=%u tag=0x%x ch=%u hz=%u bits=%u st=0x%x\r\n",
                     s, DataFormat ? DataFormat->FormatSize : 0U,
                     w ? w->wFormatTag : 0U, w ? w->nChannels : 0U,
                     w ? w->nSamplesPerSec : 0U, w ? w->wBitsPerSample : 0U, st);
        QcomAudLogFlush();
    }
#endif
    if (!NT_SUCCESS(st)) {
        s->Release();
        return st;
    }
    *Stream = s;
    return STATUS_SUCCESS;
}

/* ============================================================================
 * Topology Miniport Property Handlers & Descriptor (IMiniportTopology)
 * ========================================================================== */
static NTSTATUS TopoPropCpuResources(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_TOO_SMALL;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TopoPropVolume(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        const ULONG fullSize = sizeof(KSPROPERTY_DESCRIPTION) +
                               sizeof(KSPROPERTY_MEMBERSHEADER) +
                               (QCOMAUD_CHANNELS * sizeof(KSPROPERTY_STEPPING_LONG));
        if (Req->ValueSize == 0U) {
            Req->ValueSize = fullSize;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags        = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize    = fullSize;
            desc->PropTypeSet.Set    = g_GuidPropTypeGen;
            desc->PropTypeSet.Id     = VT_I4;
            desc->PropTypeSet.Flags  = 0U;
            desc->MembersListCount   = 1U;
            desc->Reserved           = 0U;
            if (Req->ValueSize >= fullSize) {
                PKSPROPERTY_MEMBERSHEADER mh = (PKSPROPERTY_MEMBERSHEADER)(desc + 1);
                mh->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
                mh->MembersSize  = sizeof(KSPROPERTY_STEPPING_LONG);
                mh->MembersCount = QCOMAUD_CHANNELS;
                mh->Flags        = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
                PKSPROPERTY_STEPPING_LONG rng = (PKSPROPERTY_STEPPING_LONG)(mh + 1);
                for (ULONG i = 0U; i < QCOMAUD_CHANNELS; i++) {
                    rng[i].SteppingDelta        = (ULONG)QCOMAUD_VOL_STEP_DB_FIXED;
                    rng[i].Reserved             = 0U;
                    rng[i].Bounds.SignedMinimum = QCOMAUD_VOL_MIN_DB_FIXED;
                    rng[i].Bounds.SignedMaximum = QCOMAUD_VOL_MAX_DB_FIXED;
                }
                Req->ValueSize = fullSize;
            } else {
                Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            }
            return STATUS_SUCCESS;
        }
        Req->ValueSize = fullSize;
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)QCOMAUD_CHANNELS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->ValueSize < sizeof(LONG) || !Req->Value) {
        Req->ValueSize = sizeof(LONG);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PLONG)Req->Value = QcomAudHwGetVolume(g_Hw, ch);
        Req->ValueSize = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        QcomAudHwSetVolume(g_Hw, ch, *(PLONG)Req->Value);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TopoPropMute(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize == 0U) {
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags        = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize    = sizeof(KSPROPERTY_DESCRIPTION);
            desc->PropTypeSet.Set    = g_GuidPropTypeGen;
            desc->PropTypeSet.Id     = VT_BOOL;
            desc->PropTypeSet.Flags  = 0U;
            desc->MembersListCount   = 0U;
            desc->Reserved           = 0U;
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)QCOMAUD_CHANNELS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->ValueSize < sizeof(BOOL) || !Req->Value) {
        Req->ValueSize = sizeof(BOOL);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PBOOL)Req->Value = QcomAudHwGetMute(g_Hw, ch) ? TRUE : FALSE;
        Req->ValueSize = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        QcomAudHwSetMute(g_Hw, ch, (*(PBOOL)Req->Value != 0) ? TRUE : FALSE);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS TopoPropJackDescription(_In_ PPCPROPERTY_REQUEST Req) {
    ULONG pinId = (Req->InstanceSize >= sizeof(ULONG) && Req->Instance) ? *(PULONG)Req->Instance : (ULONG)-1;
    if (pinId != 1U) {
        return STATUS_INVALID_PARAMETER;
    }
    const ULONG needSize = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize == 0U) {
            Req->ValueSize = needSize;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize < needSize || !Req->Value) {
            Req->ValueSize = needSize;
            return STATUS_BUFFER_TOO_SMALL;
        }
        PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)Req->Value;
        mi->Size  = needSize;
        mi->Count = 1U;
        PKSJACK_DESCRIPTION jd = (PKSJACK_DESCRIPTION)(mi + 1);
        jd->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        jd->Color          = 0U;
        jd->ConnectionType = eConnTypeUnknown;
        jd->GeoLocation    = eGeoLocBottom;
        jd->GenLocation    = eGenLocInternal;
        jd->PortConnection = ePortConnIntegratedDevice;
        jd->IsConnected    = TRUE;
        Req->ValueSize     = needSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static const PCPROPERTY_ITEM g_TopoVolProps[] = {
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_VOLUMELEVEL,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropVolume
    },
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_CPU_RESOURCES,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropCpuResources
    }
};

static const PCAUTOMATION_TABLE g_TopoVolAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_TopoVolProps), g_TopoVolProps,
    0, 0, NULL, 0, 0, NULL, 0
};

static const PCPROPERTY_ITEM g_TopoMuteProps[] = {
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_MUTE,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropMute
    },
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_CPU_RESOURCES,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropCpuResources
    }
};

static const PCAUTOMATION_TABLE g_TopoMuteAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_TopoMuteProps), g_TopoMuteProps,
    0, 0, NULL, 0, 0, NULL, 0
};

static const PCPROPERTY_ITEM g_TopoFilterProps[] = {
    {
        &g_GuidPropJack,
        KSPROPERTY_JACK_DESCRIPTION,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropJackDescription
    }
};

static const PCAUTOMATION_TABLE g_TopoFilterAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_TopoFilterProps), g_TopoFilterProps,
    0, 0, NULL, 0, 0, NULL, 0
};

static const PCPIN_DESCRIPTOR g_TopoPins[] = {
    /* Pin 0: Bridge In from WaveRT Pin 1 */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &g_GuidCatAudio,
            NULL,
            0
        }
    },
    /* Pin 1: Physical Stereo Speaker Out */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &g_GuidNodeSpeaker,
            NULL,
            0
        }
    }
};

static const PCNODE_DESCRIPTOR g_TopoNodes[] = {
    { 0, &g_TopoVolAuto,  &g_GuidNodeVolume, NULL },
    { 0, &g_TopoMuteAuto, &g_GuidNodeMute,   NULL }
};

static const PCCONNECTION_DESCRIPTOR g_TopoConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, 1, KSNODEPIN_STANDARD_IN },
    { 1, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};

static const GUID g_TopoCategories[] = {
    { STATIC_KSCATEGORY_AUDIO },
    { STATIC_KSCATEGORY_TOPOLOGY }
};

static PCFILTER_DESCRIPTOR g_TopoFilterDesc = {
    0,
    &g_TopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR),
    RTL_NUMBER_OF(g_TopoPins),
    g_TopoPins,
    sizeof(PCNODE_DESCRIPTOR),
    RTL_NUMBER_OF(g_TopoNodes),
    g_TopoNodes,
    RTL_NUMBER_OF(g_TopoConnections),
    g_TopoConnections,
    RTL_NUMBER_OF(g_TopoCategories),
    g_TopoCategories
};

class CSHENGTopologyMiniport : public CUnknownBase<CSHENGTopologyMiniport, IMiniportTopology> {
private:
    PPORTTOPOLOGY m_Port;

public:
    CSHENGTopologyMiniport() : m_Port(NULL) {}
    ~CSHENGTopologyMiniport() {
        if (m_Port) { m_Port->Release(); m_Port = NULL; }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) ||
               IsEqualGUIDAligned(iid, IID_IMiniportTopology);
    }

    IMP_IMiniportTopology;
};

STDMETHODIMP_(NTSTATUS) CSHENGTopologyMiniport::Init(
    _In_ PUNKNOWN      UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTTOPOLOGY Port
) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGTopologyMiniport::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_TopoFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CSHENGTopologyMiniport::DataRangeIntersection(
    _In_  ULONG        PinId,
    _In_  PKSDATARANGE DataRange,
    _In_  PKSDATARANGE MatchingDataRange,
    _In_  ULONG        OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG       ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    UNREFERENCED_PARAMETER(ResultantFormatLength);
    return STATUS_NOT_IMPLEMENTED;
}

/* ============================================================================
 * DisplayPort Audio (SM8550 DP0) WaveRT + Topology Subdevices ("WaveDP"/"TopoDP")
 * Independent from built-in 6-speaker AudioReach engine so both endpoints
 * enumerate and operate cleanly side-by-side in Windows Sound Settings.
 * ========================================================================== */
static LONG    g_DpVolFixedDb[2] = { 0, 0 };
static BOOLEAN g_DpMuted[2]      = { FALSE, FALSE };

static BOOLEAN DpIsSupportedSampleRate(ULONG Hz) {
    switch (Hz) {
    case  32000U:
    case  44100U:
    case  48000U:
    case  88200U:
    case  96000U:
    case 176400U:
    case 192000U:
        return TRUE;
    default:
        return FALSE;
    }
}

class CDpWaveRTStream : public CUnknownBase<CDpWaveRTStream, IMiniportWaveRTStreamNotification> {
private:
    PPORTWAVERTSTREAM  m_PortStream;
    KSPIN_LOCK         m_Lock;
    KTIMER             m_Timer;
    KDPC               m_Dpc;
    PKEVENT            m_NotifyEvents[QCOMAUD_MAX_NOTIFY_EVENTS];
    PMDL               m_BufferMdl;
    PVOID              m_BufferVa;
    ULONGLONG          m_BufferPa;
    ULONG              m_BufferSize;
    ULONG              m_AllocSize;
    ULONG              m_NotifyPeriodMs;
    ULONG              m_SampleRate;
    ULONG              m_Channels;
    ULONG              m_BitsPerSample;
    ULONG              m_BlockAlign;
    ULONG              m_AvgBytesPerSec;
    LARGE_INTEGER      m_StartQpc;
    LARGE_INTEGER      m_QpcFreq;
    ULONGLONG          m_AccumBytes;
    KSSTATE            m_State;

    static VOID DpTimerDpc(
        _In_     PKDPC Dpc,
        _In_opt_ PVOID DeferredContext,
        _In_opt_ PVOID SystemArgument1,
        _In_opt_ PVOID SystemArgument2
    ) {
        UNREFERENCED_PARAMETER(Dpc);
        UNREFERENCED_PARAMETER(SystemArgument1);
        UNREFERENCED_PARAMETER(SystemArgument2);
        CDpWaveRTStream *self = static_cast<CDpWaveRTStream *>(DeferredContext);
        if (!self) return;
        KeAcquireSpinLockAtDpcLevel(&self->m_Lock);
        for (ULONG i = 0U; i < QCOMAUD_MAX_NOTIFY_EVENTS; i++) {
            PKEVENT ev = self->m_NotifyEvents[i];
            if (ev) {
                KeSetEvent(ev, 0, FALSE);
            }
        }
        KeReleaseSpinLockFromDpcLevel(&self->m_Lock);
    }

    ULONGLONG ElapsedBytesLocked() const {
        if (m_State != KSSTATE_RUN || m_QpcFreq.QuadPart <= 0 || m_AvgBytesPerSec == 0U) {
            return 0ULL;
        }
        LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
        LONGLONG delta = now.QuadPart - m_StartQpc.QuadPart;
        if (delta <= 0) return 0ULL;
        ULONGLONG secs = (ULONGLONG)delta / (ULONGLONG)m_QpcFreq.QuadPart;
        ULONGLONG rem  = (ULONGLONG)delta % (ULONGLONG)m_QpcFreq.QuadPart;
        return secs * (ULONGLONG)m_AvgBytesPerSec +
               (rem * (ULONGLONG)m_AvgBytesPerSec) / (ULONGLONG)m_QpcFreq.QuadPart;
    }

    VOID StopTimer() {
        KeCancelTimer(&m_Timer);
        KeFlushQueuedDpcs();
    }

public:
    explicit CDpWaveRTStream(PPORTWAVERTSTREAM portStream)
        : m_PortStream(portStream), m_BufferMdl(NULL), m_BufferVa(NULL), m_BufferPa(0),
          m_BufferSize(0), m_AllocSize(0), m_NotifyPeriodMs(10U),
          m_SampleRate(QCOMAUD_SAMPLE_RATE), m_Channels(QCOMAUD_CHANNELS),
          m_BitsPerSample(QCOMAUD_BITS_PER_SAMPLE), m_BlockAlign(QCOMAUD_BLOCK_ALIGN),
          m_AvgBytesPerSec(QCOMAUD_AVG_BYTES_PER_SEC), m_AccumBytes(0), m_State(KSSTATE_STOP) {
        KeInitializeSpinLock(&m_Lock);
        KeInitializeTimer(&m_Timer);
        KeInitializeDpc(&m_Dpc, DpTimerDpc, this);
        RtlZeroMemory(m_NotifyEvents, sizeof(m_NotifyEvents));
        m_StartQpc.QuadPart = 0;
        m_QpcFreq.QuadPart  = 0;
        if (m_PortStream) m_PortStream->AddRef();
    }

    ~CDpWaveRTStream() {
        StopTimer();
        CleanupBuffer();
        if (m_PortStream) {
            m_PortStream->Release();
            m_PortStream = NULL;
        }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStream) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStreamNotification);
    }

    VOID CleanupBuffer() {
        StopTimer();
        KIRQL irql;
        KeAcquireSpinLock(&m_Lock, &irql);
        m_State      = KSSTATE_STOP;
        m_AccumBytes = 0ULL;
        m_BufferSize = 0U;
        m_AllocSize  = 0U;
        m_BufferPa   = 0ULL;
        KeReleaseSpinLock(&m_Lock, irql);

        if (m_BufferVa && m_BufferMdl && m_PortStream) {
            m_PortStream->UnmapAllocatedPages(m_BufferVa, m_BufferMdl);
            m_BufferVa = NULL;
        }
        if (m_BufferMdl && m_PortStream) {
            m_PortStream->FreePagesFromMdl(m_BufferMdl);
            m_BufferMdl = NULL;
        }
    }

    NTSTATUS AllocateRingCommon(
        ULONG                NotificationCount,
        ULONG                RequestedSize,
        PMDL                *AudioBufferMdl,
        ULONG               *ActualSize,
        ULONG               *OffsetFromFirstPage,
        MEMORY_CACHING_TYPE *CacheType
    ) {
        if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType || !m_PortStream) {
            return STATUS_INVALID_PARAMETER;
        }
        *AudioBufferMdl      = NULL;
        *ActualSize          = 0U;
        *OffsetFromFirstPage = 0U;
        *CacheType           = MmNonCached;

        CleanupBuffer();

        ULONG nCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
        if (nCount > 8U) nCount = 8U;

        ULONG bytes5ms = (m_AvgBytesPerSec / 200U);
        if (bytes5ms < m_BlockAlign) bytes5ms = m_BlockAlign;
        bytes5ms = ((bytes5ms + m_BlockAlign - 1U) / m_BlockAlign) * m_BlockAlign;

        ULONG gran = nCount * bytes5ms;
        ULONG sz   = RequestedSize;
        if (sz < 2U * bytes5ms) sz = 2U * bytes5ms;
        sz = ((sz + gran - 1U) / gran) * gran;
        ULONG maxSz = 65536U;
        if (sz > maxSz) sz = (maxSz / gran) * gran;
        if (sz < gran) sz = gran;

        ULONG allocSz = (sz + 0xFFFU) & ~0xFFFU;
        PHYSICAL_ADDRESS lo, hi;
        lo.QuadPart = 0;
        hi.QuadPart = 0xFFFFFFFFULL;

        PMDL mdl = m_PortStream->AllocateContiguousPagesForMdl(lo, hi, allocSz);
        if (!mdl) return STATUS_INSUFFICIENT_RESOURCES;

        PVOID va = m_PortStream->MapAllocatedPages(mdl, MmNonCached);
        if (!va) {
            m_PortStream->FreePagesFromMdl(mdl);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(va, allocSz);
        ULONGLONG basePa = (ULONGLONG)m_PortStream->GetPhysicalPageAddress(mdl, 0).QuadPart;

        ULONG periodMs = 10U;
        if (m_AvgBytesPerSec > 0U) {
            ULONGLONG ms = ((ULONGLONG)sz * 1000ULL) / ((ULONGLONG)m_AvgBytesPerSec * (ULONGLONG)nCount);
            if (ms < 5ULL) ms = 5ULL;
            if (ms > 100ULL) ms = 100ULL;
            periodMs = (ULONG)ms;
        }

        KIRQL irql;
        KeAcquireSpinLock(&m_Lock, &irql);
        m_BufferMdl      = mdl;
        m_BufferVa       = va;
        m_BufferPa       = basePa;
        m_BufferSize     = sz;
        m_AllocSize      = allocSz;
        m_NotifyPeriodMs = periodMs;
        m_AccumBytes     = 0ULL;
        KeReleaseSpinLock(&m_Lock, irql);

        *AudioBufferMdl      = mdl;
        *ActualSize          = sz;
        *OffsetFromFirstPage = 0U;
        *CacheType           = MmNonCached;
#if QCOMAUD_VERBOSE_LOG
        QcomAudLogFmt("[DP-RT] AllocRing ok n=%u sz=%u period=%ums rate=%u bits=%u\r\n",
                      nCount, sz, periodMs, m_SampleRate, m_BitsPerSample);
        QcomAudLogFlush();
#endif
        return STATUS_SUCCESS;
    }

    IMP_IMiniportWaveRTStream;
    IMP_IMiniportWaveRTStreamNotification;
};

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::SetFormat(_In_ PKSDATAFORMAT DataFormat) {
    if (!DataFormat || DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) {
        return STATUS_INVALID_PARAMETER;
    }
    const WAVEFORMATEX *wfx = &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx;
    if (wfx->nChannels != 2U ||
        !DpIsSupportedSampleRate(wfx->nSamplesPerSec) ||
        (wfx->wBitsPerSample != 16U && wfx->wBitsPerSample != 24U)) {
        return STATUS_NO_MATCH;
    }
    m_Channels       = wfx->nChannels;
    m_SampleRate     = wfx->nSamplesPerSec;
    m_BitsPerSample  = wfx->wBitsPerSample;
    m_BlockAlign     = (m_Channels * m_BitsPerSample) / 8U;
    m_AvgBytesPerSec = m_SampleRate * m_BlockAlign;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::SetState(_In_ KSSTATE State) {
    KIRQL irql;
    if (State == KSSTATE_RUN) {
        KeAcquireSpinLock(&m_Lock, &irql);
        BOOLEAN startTimer = (m_State != KSSTATE_RUN);
        if (startTimer) {
            m_StartQpc = KeQueryPerformanceCounter(&m_QpcFreq);
            m_State = KSSTATE_RUN;
        }
        ULONG periodMs = m_NotifyPeriodMs ? m_NotifyPeriodMs : 10U;
        KeReleaseSpinLock(&m_Lock, irql);

        if (startTimer) {
            LARGE_INTEGER due;
            due.QuadPart = -((LONGLONG)periodMs * 10000LL);
            KeSetTimerEx(&m_Timer, due, (LONG)periodMs, &m_Dpc);
        }
    } else if (State == KSSTATE_PAUSE) {
        KeAcquireSpinLock(&m_Lock, &irql);
        if (m_State == KSSTATE_RUN) {
            m_AccumBytes += ElapsedBytesLocked();
            m_State = KSSTATE_PAUSE;
        }
        KeReleaseSpinLock(&m_Lock, irql);
        StopTimer();
    } else {
        KeAcquireSpinLock(&m_Lock, &irql);
        if (m_State == KSSTATE_RUN) {
            m_AccumBytes += ElapsedBytesLocked();
        }
        if (State == KSSTATE_STOP) {
            m_AccumBytes = 0ULL;
        }
        m_State = State;
        KeReleaseSpinLock(&m_Lock, irql);
        StopTimer();
    }
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::GetPosition(_Out_ PKSAUDIO_POSITION Position) {
    if (!Position) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&m_Lock, &irql);
    ULONGLONG playOff = 0ULL;
    ULONGLONG writeOff = 0ULL;
    if (m_BufferSize > 0U && m_BlockAlign > 0U) {
        ULONGLONG total = m_AccumBytes + ElapsedBytesLocked();
        playOff = total % (ULONGLONG)m_BufferSize;
        playOff = (playOff / (ULONGLONG)m_BlockAlign) * (ULONGLONG)m_BlockAlign;
        if (m_State == KSSTATE_RUN) {
            writeOff = (playOff + (ULONGLONG)QCOMAUD_HW_FIFO_BYTES) % (ULONGLONG)m_BufferSize;
            writeOff = (writeOff / (ULONGLONG)m_BlockAlign) * (ULONGLONG)m_BlockAlign;
        } else {
            writeOff = playOff;
        }
    }
    KeReleaseSpinLock(&m_Lock, irql);
    Position->PlayOffset  = playOff;
    Position->WriteOffset = writeOff;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::AllocateAudioBuffer(
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType
) {
    return AllocateRingCommon(2U, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CDpWaveRTStream::FreeAudioBuffer(
    _In_opt_ PMDL  AudioBufferMdl,
    _In_     ULONG BufferSize
) {
    UNREFERENCED_PARAMETER(AudioBufferMdl);
    UNREFERENCED_PARAMETER(BufferSize);
    CleanupBuffer();
}

STDMETHODIMP_(VOID) CDpWaveRTStream::GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY *hwLatency) {
    if (!hwLatency) return;
    hwLatency->FifoSize     = QCOMAUD_HW_FIFO_BYTES;
    hwLatency->ChipsetDelay = 0U;
    hwLatency->CodecDelay   = 0U;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::AllocateBufferWithNotification(
    _In_  ULONG                NotificationCount,
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType
) {
    return AllocateRingCommon(NotificationCount, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CDpWaveRTStream::FreeBufferWithNotification(
    _In_ PMDL  AudioBufferMdl,
    _In_ ULONG BufferSize
) {
    UNREFERENCED_PARAMETER(AudioBufferMdl);
    UNREFERENCED_PARAMETER(BufferSize);
    CleanupBuffer();
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::RegisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
    if (!NotificationEvent) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&m_Lock, &irql);
    for (ULONG i = 0U; i < QCOMAUD_MAX_NOTIFY_EVENTS; i++) {
        if (m_NotifyEvents[i] == NotificationEvent) {
            KeReleaseSpinLock(&m_Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    for (ULONG i = 0U; i < QCOMAUD_MAX_NOTIFY_EVENTS; i++) {
        if (m_NotifyEvents[i] == NULL) {
            m_NotifyEvents[i] = NotificationEvent;
            KeReleaseSpinLock(&m_Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&m_Lock, irql);
    return STATUS_INSUFFICIENT_RESOURCES;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTStream::UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
    if (!NotificationEvent) return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&m_Lock, &irql);
    for (ULONG i = 0U; i < QCOMAUD_MAX_NOTIFY_EVENTS; i++) {
        if (m_NotifyEvents[i] == NotificationEvent) {
            m_NotifyEvents[i] = NULL;
            KeReleaseSpinLock(&m_Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&m_Lock, irql);
    return STATUS_NOT_FOUND;
}

static KSDATARANGE_AUDIO g_DpWavePinDataRangePcm = {
    {
        sizeof(KSDATARANGE_AUDIO),
        0,
        0,
        0,
        { STATIC_KSDATAFORMAT_TYPE_AUDIO },
        { STATIC_KSDATAFORMAT_SUBTYPE_PCM },
        { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX }
    },
    2U,       /* MaximumChannels */
    16U,      /* MinimumBitsPerSample */
    24U,      /* MaximumBitsPerSample */
    32000U,   /* MinimumSampleFrequency */
    192000U   /* MaximumSampleFrequency */
};

static PKSDATARANGE g_DpWaveHostPinRanges[] = {
    (PKSDATARANGE)&g_DpWavePinDataRangePcm
};

static const PCPIN_DESCRIPTOR g_DpWavePins[] = {
    /* Pin 0: WaveDP Host Render Sink */
    {
        1, 1, 0,
        NULL,
        {
            0, NULL,
            0, NULL,
            RTL_NUMBER_OF(g_DpWaveHostPinRanges), g_DpWaveHostPinRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_SINK,
            &g_GuidCatAudio,
            NULL,
            0
        }
    },
    /* Pin 1: WaveDP Bridge Out -> TopoDP Bridge In */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL,
            0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &g_GuidCatAudio,
            NULL,
            0
        }
    }
};

static PCFILTER_DESCRIPTOR g_DpWaveFilterDesc = {
    0,
    NULL,
    sizeof(PCPIN_DESCRIPTOR),
    RTL_NUMBER_OF(g_DpWavePins),
    g_DpWavePins,
    sizeof(PCNODE_DESCRIPTOR),
    RTL_NUMBER_OF(g_WaveNodes),
    g_WaveNodes,
    RTL_NUMBER_OF(g_WaveConnections),
    g_WaveConnections,
    RTL_NUMBER_OF(g_WaveCategories),
    g_WaveCategories
};

class CDpWaveRTMiniport : public CUnknownBase<CDpWaveRTMiniport, IMiniportWaveRT> {
private:
    PPORTWAVERT m_Port;

public:
    CDpWaveRTMiniport() : m_Port(NULL) {}
    ~CDpWaveRTMiniport() {
        if (m_Port) { m_Port->Release(); m_Port = NULL; }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRT);
    }

    IMP_IMiniportWaveRT;
};

STDMETHODIMP_(NTSTATUS) CDpWaveRTMiniport::Init(
    _In_ PUNKNOWN      UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTWAVERT   Port
) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTMiniport::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_DpWaveFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTMiniport::DataRangeIntersection(
    _In_  ULONG        PinId,
    _In_  PKSDATARANGE DataRange,
    _In_  PKSDATARANGE MatchingDataRange,
    _In_  ULONG        OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG       ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(MatchingDataRange);
    if (!DataRange || !ResultantFormatLength || PinId != 0U) {
        return STATUS_NOT_IMPLEMENTED;
    }
    if ((!IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidFmtAudio) &&
         !IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidWildcard)) ||
        (!IsEqualGUIDAligned(DataRange->SubFormat, g_GuidSubPcm) &&
         !IsEqualGUIDAligned(DataRange->SubFormat, g_GuidWildcard)) ||
        DataRange->FormatSize < sizeof(KSDATARANGE_AUDIO)) {
        return STATUS_NO_MATCH;
    }

    const KSDATARANGE_AUDIO *ar = (const KSDATARANGE_AUDIO *)DataRange;
    if (ar->MaximumChannels < 2U) {
        return STATUS_NO_MATCH;
    }

    ULONG bits = 0U;
    if (ar->MinimumBitsPerSample <= 16U && ar->MaximumBitsPerSample >= 16U) {
        bits = 16U;
    } else if (ar->MinimumBitsPerSample <= 24U && ar->MaximumBitsPerSample >= 24U) {
        bits = 24U;
    } else {
        return STATUS_NO_MATCH;
    }

    static const ULONG kDpRates[] = { 48000U, 44100U, 96000U, 192000U, 88200U, 176400U, 32000U };
    ULONG rate = 0U;
    for (ULONG i = 0U; i < RTL_NUMBER_OF(kDpRates); i++) {
        if (kDpRates[i] >= ar->MinimumSampleFrequency && kDpRates[i] <= ar->MaximumSampleFrequency) {
            rate = kDpRates[i];
            break;
        }
    }
    if (rate == 0U) {
        return STATUS_NO_MATCH;
    }

    const ULONG needSize = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
    *ResultantFormatLength = needSize;
    if (OutputBufferLength == 0U) {
        return STATUS_BUFFER_OVERFLOW;
    }
    if (OutputBufferLength < needSize || !ResultantFormat) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    USHORT blockAlign = (USHORT)((2U * bits) / 8U);
    KSDATAFORMAT_WAVEFORMATEXTENSIBLE *out = (KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)ResultantFormat;
    RtlZeroMemory(out, needSize);
    out->DataFormat.FormatSize                      = needSize;
    out->DataFormat.MajorFormat                     = g_GuidFmtAudio;
    out->DataFormat.SubFormat                       = g_GuidSubPcm;
    out->DataFormat.Specifier                       = g_GuidSpecWfx;
    out->DataFormat.SampleSize                      = blockAlign;
    out->WaveFormatExt.Format.wFormatTag            = WAVE_FORMAT_EXTENSIBLE;
    out->WaveFormatExt.Format.nChannels             = 2U;
    out->WaveFormatExt.Format.nSamplesPerSec        = rate;
    out->WaveFormatExt.Format.wBitsPerSample        = (USHORT)bits;
    out->WaveFormatExt.Format.nBlockAlign           = blockAlign;
    out->WaveFormatExt.Format.nAvgBytesPerSec       = rate * (ULONG)blockAlign;
    out->WaveFormatExt.Format.cbSize                = 22U;
    out->WaveFormatExt.Samples.wValidBitsPerSample  = (USHORT)bits;
    out->WaveFormatExt.dwChannelMask                = KSAUDIO_SPEAKER_STEREO;
    out->WaveFormatExt.SubFormat                    = g_GuidSubPcm;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTMiniport::GetDeviceDescription(_Out_ PDEVICE_DESCRIPTION DeviceDescription) {
    UNREFERENCED_PARAMETER(DeviceDescription);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CDpWaveRTMiniport::NewStream(
    _Out_ PMINIPORTWAVERTSTREAM *Stream,
    _In_  PPORTWAVERTSTREAM      PortStream,
    _In_  ULONG                  Pin,
    _In_  BOOLEAN                Capture,
    _In_  PKSDATAFORMAT          DataFormat
) {
    if (!Stream || !PortStream || Pin != 0U || Capture) {
        return STATUS_INVALID_PARAMETER;
    }
    *Stream = NULL;

    CDpWaveRTStream *s = CDpWaveRTStream::Create(PortStream);
    if (!s) return STATUS_INSUFFICIENT_RESOURCES;

    NTSTATUS st = s->SetFormat(DataFormat);
    if (!NT_SUCCESS(st)) {
        s->Release();
        return st;
    }
    *Stream = s;
    return STATUS_SUCCESS;
}

/* DisplayPort Audio Topology Miniport ("TopoDP") */
static NTSTATUS DpTopoPropVolume(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        const ULONG fullSize = sizeof(KSPROPERTY_DESCRIPTION) +
                               sizeof(KSPROPERTY_MEMBERSHEADER) +
                               (QCOMAUD_CHANNELS * sizeof(KSPROPERTY_STEPPING_LONG));
        if (Req->ValueSize == 0U) {
            Req->ValueSize = fullSize;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags        = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize    = fullSize;
            desc->PropTypeSet.Set    = g_GuidPropTypeGen;
            desc->PropTypeSet.Id     = VT_I4;
            desc->PropTypeSet.Flags  = 0U;
            desc->MembersListCount   = 1U;
            desc->Reserved           = 0U;
            if (Req->ValueSize >= fullSize) {
                PKSPROPERTY_MEMBERSHEADER mh = (PKSPROPERTY_MEMBERSHEADER)(desc + 1);
                mh->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
                mh->MembersSize  = sizeof(KSPROPERTY_STEPPING_LONG);
                mh->MembersCount = QCOMAUD_CHANNELS;
                mh->Flags        = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
                PKSPROPERTY_STEPPING_LONG rng = (PKSPROPERTY_STEPPING_LONG)(mh + 1);
                for (ULONG i = 0U; i < QCOMAUD_CHANNELS; i++) {
                    rng[i].SteppingDelta        = (ULONG)QCOMAUD_VOL_STEP_DB_FIXED;
                    rng[i].Reserved             = 0U;
                    rng[i].Bounds.SignedMinimum = QCOMAUD_VOL_MIN_DB_FIXED;
                    rng[i].Bounds.SignedMaximum = QCOMAUD_VOL_MAX_DB_FIXED;
                }
                Req->ValueSize = fullSize;
            } else {
                Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            }
            return STATUS_SUCCESS;
        }
        Req->ValueSize = fullSize;
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)QCOMAUD_CHANNELS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->ValueSize < sizeof(LONG) || !Req->Value) {
        Req->ValueSize = sizeof(LONG);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PLONG)Req->Value = (ch == 1) ? g_DpVolFixedDb[1] : g_DpVolFixedDb[0];
        Req->ValueSize = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        LONG v = *(PLONG)Req->Value;
        if (v > QCOMAUD_VOL_MAX_DB_FIXED) v = QCOMAUD_VOL_MAX_DB_FIXED;
        if (v < QCOMAUD_VOL_MIN_DB_FIXED) v = QCOMAUD_VOL_MIN_DB_FIXED;
        if (ch < 0) {
            g_DpVolFixedDb[0] = v;
            g_DpVolFixedDb[1] = v;
        } else if (ch == 0 || ch == 1) {
            g_DpVolFixedDb[ch] = v;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS DpTopoPropMute(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize == 0U) {
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags        = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize    = sizeof(KSPROPERTY_DESCRIPTION);
            desc->PropTypeSet.Set    = g_GuidPropTypeGen;
            desc->PropTypeSet.Id     = VT_BOOL;
            desc->PropTypeSet.Flags  = 0U;
            desc->MembersListCount   = 0U;
            desc->Reserved           = 0U;
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)QCOMAUD_CHANNELS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->ValueSize < sizeof(BOOL) || !Req->Value) {
        Req->ValueSize = sizeof(BOOL);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PBOOL)Req->Value = ((ch == 1) ? g_DpMuted[1] : g_DpMuted[0]) ? TRUE : FALSE;
        Req->ValueSize = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        BOOLEAN m = (*(PBOOL)Req->Value != 0) ? TRUE : FALSE;
        if (ch < 0) {
            g_DpMuted[0] = m;
            g_DpMuted[1] = m;
        } else if (ch == 0 || ch == 1) {
            g_DpMuted[ch] = m;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS DpTopoPropJackDescription(_In_ PPCPROPERTY_REQUEST Req) {
    ULONG pinId = (Req->InstanceSize >= sizeof(ULONG) && Req->Instance) ? *(PULONG)Req->Instance : (ULONG)-1;
    if (pinId != 1U) {
        return STATUS_INVALID_PARAMETER;
    }
    const ULONG needSize = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize == 0U) {
            Req->ValueSize = needSize;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize < needSize || !Req->Value) {
            Req->ValueSize = needSize;
            return STATUS_BUFFER_TOO_SMALL;
        }
        PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)Req->Value;
        mi->Size  = needSize;
        mi->Count = 1U;
        PKSJACK_DESCRIPTION jd = (PKSJACK_DESCRIPTION)(mi + 1);
        jd->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        jd->Color          = 0U;
        jd->ConnectionType = eConnTypeOtherDigital;
        jd->GeoLocation    = eGeoLocHDMI;
        jd->GenLocation    = eGenLocPrimaryBox;
        jd->PortConnection = ePortConnJack;
        jd->IsConnected    = FALSE; /* Avoid hijacking default audio from 6-speaker built-in Speakers when no DP monitor is attached */
        Req->ValueSize     = needSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static const PCPROPERTY_ITEM g_DpTopoVolProps[] = {
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_VOLUMELEVEL,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        DpTopoPropVolume
    },
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_CPU_RESOURCES,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropCpuResources
    }
};

static const PCAUTOMATION_TABLE g_DpTopoVolAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_DpTopoVolProps), g_DpTopoVolProps,
    0, 0, NULL, 0, 0, NULL, 0
};

static const PCPROPERTY_ITEM g_DpTopoMuteProps[] = {
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_MUTE,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        DpTopoPropMute
    },
    {
        &g_GuidPropAudio,
        KSPROPERTY_AUDIO_CPU_RESOURCES,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        TopoPropCpuResources
    }
};

static const PCAUTOMATION_TABLE g_DpTopoMuteAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_DpTopoMuteProps), g_DpTopoMuteProps,
    0, 0, NULL, 0, 0, NULL, 0
};

static const PCPROPERTY_ITEM g_DpTopoFilterProps[] = {
    {
        &g_GuidPropJack,
        KSPROPERTY_JACK_DESCRIPTION,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        DpTopoPropJackDescription
    }
};

static const PCAUTOMATION_TABLE g_DpTopoFilterAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_DpTopoFilterProps), g_DpTopoFilterProps,
    0, 0, NULL, 0, 0, NULL, 0
};

static const PCPIN_DESCRIPTOR g_DpTopoPins[] = {
    /* Pin 0: Bridge In from WaveDP Pin 1 */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &g_GuidCatAudio,
            NULL,
            0
        }
    },
    /* Pin 1: Digital DisplayPort Audio Out (SM8550 DP0) */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &g_GuidNodeDisplayPort,
            NULL,
            0
        }
    }
};

static const PCNODE_DESCRIPTOR g_DpTopoNodes[] = {
    { 0, &g_DpTopoVolAuto,  &g_GuidNodeVolume, NULL },
    { 0, &g_DpTopoMuteAuto, &g_GuidNodeMute,   NULL }
};

static PCFILTER_DESCRIPTOR g_DpTopoFilterDesc = {
    0,
    &g_DpTopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR),
    RTL_NUMBER_OF(g_DpTopoPins),
    g_DpTopoPins,
    sizeof(PCNODE_DESCRIPTOR),
    RTL_NUMBER_OF(g_DpTopoNodes),
    g_DpTopoNodes,
    RTL_NUMBER_OF(g_TopoConnections),
    g_TopoConnections,
    RTL_NUMBER_OF(g_TopoCategories),
    g_TopoCategories
};

class CDpTopologyMiniport : public CUnknownBase<CDpTopologyMiniport, IMiniportTopology> {
private:
    PPORTTOPOLOGY m_Port;

public:
    CDpTopologyMiniport() : m_Port(NULL) {}
    ~CDpTopologyMiniport() {
        if (m_Port) { m_Port->Release(); m_Port = NULL; }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) ||
               IsEqualGUIDAligned(iid, IID_IMiniportTopology);
    }

    IMP_IMiniportTopology;
};

STDMETHODIMP_(NTSTATUS) CDpTopologyMiniport::Init(
    _In_ PUNKNOWN      UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTTOPOLOGY Port
) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpTopologyMiniport::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_DpTopoFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CDpTopologyMiniport::DataRangeIntersection(
    _In_  ULONG        PinId,
    _In_  PKSDATARANGE DataRange,
    _In_  PKSDATARANGE MatchingDataRange,
    _In_  ULONG        OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG       ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    UNREFERENCED_PARAMETER(ResultantFormatLength);
    return STATUS_NOT_IMPLEMENTED;
}

/* ============================================================================
 * Internal Stereo Microphone Capture WaveRT + Topology ("WaveMic" / "TopoMic")
 *   WCD9380 AMIC1/5 (ADC1/4) -> SoundWire TX -> LPASS TX Macro -> TX_CODEC_DMA_TX_3
 * ========================================================================== */
class CMicWaveRTStream : public CUnknownBase<CMicWaveRTStream, IMiniportWaveRTStreamNotification> {
private:
    QCOM_AUD_HW       *m_Hw;
    PPORTWAVERTSTREAM  m_PortStream;
    PMDL               m_BufferMdl;
    PVOID              m_BufferVa;
    ULONGLONG          m_BufferPa;
    ULONG              m_BufferSize;
    ULONG              m_AllocSize;
    ULONG              m_FifoBytes;
    KSSTATE            m_State;

    VOID CleanupBuffer() {
        if (m_Hw) QcomAudHwCapDetachRing(m_Hw);
        if (m_BufferVa && m_BufferMdl && m_PortStream) {
            m_PortStream->UnmapAllocatedPages(m_BufferVa, m_BufferMdl);
        }
        if (m_BufferMdl && m_PortStream) {
            m_PortStream->FreePagesFromMdl(m_BufferMdl);
            m_BufferMdl = NULL;
        }
        m_BufferVa = NULL; m_BufferPa = 0; m_BufferSize = 0; m_AllocSize = 0;
    }

    NTSTATUS AllocateRingCommon(
        ULONG NotificationCount, ULONG RequestedSize, PMDL *AudioBufferMdl,
        ULONG *ActualSize, ULONG *OffsetFromFirstPage, MEMORY_CACHING_TYPE *CacheType
    ) {
        if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType || !m_PortStream) {
            return STATUS_INVALID_PARAMETER;
        }
        CleanupBuffer();

        ULONG ringSz = (RequestedSize + QCOMAUD_BLOCK_ALIGN - 1U) & ~(QCOMAUD_BLOCK_ALIGN - 1U);
        if (ringSz < QCOMAUD_10MS_BYTES * 2U) ringSz = QCOMAUD_10MS_BYTES * 2U;
        if (ringSz > 256U * 1024U) ringSz = 256U * 1024U;
        ULONG allocSz = (ringSz + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);

        PHYSICAL_ADDRESS lo, hi;
        lo.QuadPart = 0; hi.QuadPart = 0xFFFFFFFFULL;
        PMDL mdl = m_PortStream->AllocateContiguousPagesForMdl(lo, hi, allocSz);
        if (!mdl) return STATUS_INSUFFICIENT_RESOURCES;

        PVOID va = m_PortStream->MapAllocatedPages(mdl, MmNonCached);
        if (!va) {
            m_PortStream->FreePagesFromMdl(mdl);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(va, allocSz);

        m_BufferMdl  = mdl;
        m_BufferVa   = va;
        m_BufferPa   = (ULONGLONG)m_PortStream->GetPhysicalPageAddress(mdl, 0).QuadPart;
        m_BufferSize = ringSz;
        m_AllocSize  = allocSz;

        NTSTATUS st = QcomAudHwCapAttachRing(m_Hw, va, m_BufferPa, ringSz, allocSz, NotificationCount, &m_FifoBytes);
        if (!NT_SUCCESS(st)) {
            CleanupBuffer();
            return st;
        }
        *AudioBufferMdl      = mdl;
        *ActualSize          = ringSz;
        *OffsetFromFirstPage = 0U;
        *CacheType           = MmNonCached;
        return STATUS_SUCCESS;
    }

public:
    CMicWaveRTStream(QCOM_AUD_HW *hw, PPORTWAVERTSTREAM ps)
        : m_Hw(hw), m_PortStream(ps), m_BufferMdl(NULL), m_BufferVa(NULL),
          m_BufferPa(0), m_BufferSize(0), m_AllocSize(0), m_FifoBytes(QCOMAUD_HW_FIFO_BYTES),
          m_State(KSSTATE_STOP) {
        if (m_PortStream) m_PortStream->AddRef();
    }
    ~CMicWaveRTStream() {
        CleanupBuffer();
        if (m_PortStream) { m_PortStream->Release(); m_PortStream = NULL; }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStream) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRTStreamNotification);
    }

    STDMETHODIMP_(NTSTATUS) SetFormat(_In_ PKSDATAFORMAT DataFormat) {
        if (!DataFormat) return STATUS_INVALID_PARAMETER;
        if (DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) return STATUS_INVALID_PARAMETER;
        const WAVEFORMATEX *wf = &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx;
        if (wf->nChannels != QCOMAUD_CHANNELS || wf->nSamplesPerSec != QCOMAUD_SAMPLE_RATE ||
            wf->wBitsPerSample != QCOMAUD_BITS_PER_SAMPLE) {
            return STATUS_NO_MATCH;
        }
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) SetState(_In_ KSSTATE State) {
        NTSTATUS st = STATUS_SUCCESS;
        if (State == KSSTATE_RUN && m_State != KSSTATE_RUN) {
            st = QcomAudHwCapStartStream(m_Hw);
        } else if (m_State == KSSTATE_RUN && State != KSSTATE_RUN) {
            QcomAudHwCapStopStream(m_Hw, (State == KSSTATE_STOP) ? TRUE : FALSE);
        } else if (State == KSSTATE_STOP && m_State != KSSTATE_STOP) {
            QcomAudHwCapStopStream(m_Hw, TRUE);
        }
        if (!NT_SUCCESS(st) || QCOMAUD_VERBOSE_LOG) {
            QcomAudLogFmt("[MIC-RT] SetState %d -> %d st=0x%x\r\n", (int)m_State, (int)State, (unsigned)st);
            QcomAudLogFlush();
        }
        if (NT_SUCCESS(st)) m_State = State;
        return st;
    }

    STDMETHODIMP_(NTSTATUS) GetPosition(_Out_ PKSAUDIO_POSITION Position) {
        if (!Position) return STATUS_INVALID_PARAMETER;
        ULONGLONG w = 0, r = 0;
        QcomAudHwCapGetPosition(m_Hw, &w, &r);
        Position->PlayOffset  = r;
        Position->WriteOffset = w;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) AllocateAudioBuffer(
        _In_ ULONG RequestedSize, _Out_ PMDL *AudioBufferMdl, _Out_ ULONG *ActualSize,
        _Out_ ULONG *OffsetFromFirstPage, _Out_ MEMORY_CACHING_TYPE *CacheType
    ) {
        return AllocateRingCommon(0U, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
    }

    STDMETHODIMP_(VOID) FreeAudioBuffer(_In_opt_ PMDL AudioBufferMdl, _In_ ULONG BufferSize) {
        UNREFERENCED_PARAMETER(AudioBufferMdl); UNREFERENCED_PARAMETER(BufferSize);
        CleanupBuffer();
    }

    STDMETHODIMP_(VOID) GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY *hwLatency) {
        if (!hwLatency) return;
        hwLatency->FifoSize     = m_FifoBytes;
        hwLatency->ChipsetDelay = 0U;
        hwLatency->CodecDelay   = 0U;
    }

    STDMETHODIMP_(NTSTATUS) GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
        UNREFERENCED_PARAMETER(Register);
        return STATUS_NOT_SUPPORTED;
    }

    STDMETHODIMP_(NTSTATUS) GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER *Register) {
        UNREFERENCED_PARAMETER(Register);
        return STATUS_NOT_SUPPORTED;
    }

    STDMETHODIMP_(NTSTATUS) AllocateBufferWithNotification(
        _In_ ULONG NotificationCount, _In_ ULONG RequestedSize, _Out_ PMDL *AudioBufferMdl,
        _Out_ ULONG *ActualSize, _Out_ ULONG *OffsetFromFirstPage, _Out_ MEMORY_CACHING_TYPE *CacheType
    ) {
        return AllocateRingCommon(NotificationCount, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
    }

    STDMETHODIMP_(VOID) FreeBufferWithNotification(_In_ PMDL AudioBufferMdl, _In_ ULONG BufferSize) {
        UNREFERENCED_PARAMETER(AudioBufferMdl); UNREFERENCED_PARAMETER(BufferSize);
        CleanupBuffer();
    }

    STDMETHODIMP_(NTSTATUS) RegisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
        return QcomAudHwCapRegisterEvent(m_Hw, NotificationEvent);
    }

    STDMETHODIMP_(NTSTATUS) UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
        return QcomAudHwCapUnregisterEvent(m_Hw, NotificationEvent);
    }
};

static const PCPIN_DESCRIPTOR g_MicWavePins[] = {
    /* Pin 0: Bridge In from TopoMic Pin 1 */
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
            &g_GuidCatAudio, NULL, 0
        }
    },
    /* Pin 1: WaveRT Host Capture Out (48kHz 16-bit 2ch Stereo PCM) */
    {
        1, 1, 0, NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_WaveHostPinRanges), g_WaveHostPinRanges,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_SINK,
            &g_GuidCatAudio, NULL, 0
        }
    }
};

static const PCNODE_DESCRIPTOR g_MicWaveNodes[] = {
    { 0, NULL, &g_GuidNodeAdc, NULL }
};

static const PCCONNECTION_DESCRIPTOR g_MicWaveConnections[] = {
    { PCFILTER_NODE, 0, 0, KSNODEPIN_STANDARD_IN },
    { 0, KSNODEPIN_STANDARD_OUT, PCFILTER_NODE, 1 }
};

static const GUID g_MicWaveCategories[] = {
    { STATIC_KSCATEGORY_AUDIO },
    { STATIC_KSCATEGORY_CAPTURE },
    { STATIC_KSCATEGORY_REALTIME }
};

static PCFILTER_DESCRIPTOR g_MicWaveFilterDesc = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(g_MicWavePins), g_MicWavePins,
    sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(g_MicWaveNodes), g_MicWaveNodes,
    RTL_NUMBER_OF(g_MicWaveConnections), g_MicWaveConnections,
    RTL_NUMBER_OF(g_MicWaveCategories), g_MicWaveCategories
};

class CMicWaveRTMiniport : public CUnknownBase<CMicWaveRTMiniport, IMiniportWaveRT> {
private:
    QCOM_AUD_HW *m_Hw;
    PPORTWAVERT  m_Port;

public:
    explicit CMicWaveRTMiniport(QCOM_AUD_HW *hw) : m_Hw(hw), m_Port(NULL) {}
    ~CMicWaveRTMiniport() {
        if (m_Port) { m_Port->Release(); m_Port = NULL; }
    }

    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) ||
               IsEqualGUIDAligned(iid, IID_IMiniportWaveRT);
    }

    STDMETHODIMP_(NTSTATUS) Init(
        _In_ PUNKNOWN UnknownAdapter, _In_ PRESOURCELIST ResourceList, _In_ PPORTWAVERT Port
    ) {
        UNREFERENCED_PARAMETER(UnknownAdapter); UNREFERENCED_PARAMETER(ResourceList);
        if (!Port) return STATUS_INVALID_PARAMETER;
        m_Port = Port; m_Port->AddRef();
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
        if (!Description) return STATUS_INVALID_PARAMETER;
        *Description = &g_MicWaveFilterDesc;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(
        _In_ ULONG PinId, _In_ PKSDATARANGE DataRange, _In_ PKSDATARANGE MatchingDataRange,
        _In_ ULONG OutputBufferLength,
        _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
        _Out_ PULONG ResultantFormatLength
    ) {
        UNREFERENCED_PARAMETER(MatchingDataRange);
        if (!DataRange || !ResultantFormatLength || PinId != 1U) return STATUS_NOT_IMPLEMENTED;
        if ((!IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidFmtAudio) &&
             !IsEqualGUIDAligned(DataRange->MajorFormat, g_GuidWildcard)) ||
            (!IsEqualGUIDAligned(DataRange->SubFormat, g_GuidSubPcm) &&
             !IsEqualGUIDAligned(DataRange->SubFormat, g_GuidWildcard)) ||
            DataRange->FormatSize < sizeof(KSDATARANGE_AUDIO)) {
            return STATUS_NO_MATCH;
        }
        const KSDATARANGE_AUDIO *ar = (const KSDATARANGE_AUDIO *)DataRange;
        if (ar->MaximumChannels < QCOMAUD_CHANNELS ||
            ar->MinimumBitsPerSample > QCOMAUD_BITS_PER_SAMPLE ||
            ar->MaximumBitsPerSample < QCOMAUD_BITS_PER_SAMPLE ||
            ar->MinimumSampleFrequency > QCOMAUD_SAMPLE_RATE ||
            ar->MaximumSampleFrequency < QCOMAUD_SAMPLE_RATE) {
            return STATUS_NO_MATCH;
        }
        const ULONG needSize = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
        *ResultantFormatLength = needSize;
        if (OutputBufferLength == 0U) return STATUS_BUFFER_OVERFLOW;
        if (OutputBufferLength < needSize || !ResultantFormat) return STATUS_BUFFER_TOO_SMALL;
        KSDATAFORMAT_WAVEFORMATEXTENSIBLE *out = (KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)ResultantFormat;
        RtlZeroMemory(out, needSize);
        out->DataFormat.FormatSize                     = needSize;
        out->DataFormat.MajorFormat                    = g_GuidFmtAudio;
        out->DataFormat.SubFormat                      = g_GuidSubPcm;
        out->DataFormat.Specifier                      = g_GuidSpecWfx;
        out->DataFormat.SampleSize                     = QCOMAUD_BLOCK_ALIGN;
        out->WaveFormatExt.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
        out->WaveFormatExt.Format.nChannels            = QCOMAUD_CHANNELS;
        out->WaveFormatExt.Format.nSamplesPerSec       = QCOMAUD_SAMPLE_RATE;
        out->WaveFormatExt.Format.wBitsPerSample       = QCOMAUD_BITS_PER_SAMPLE;
        out->WaveFormatExt.Format.nBlockAlign          = QCOMAUD_BLOCK_ALIGN;
        out->WaveFormatExt.Format.nAvgBytesPerSec      = QCOMAUD_AVG_BYTES_PER_SEC;
        out->WaveFormatExt.Format.cbSize               = 22U;
        out->WaveFormatExt.Samples.wValidBitsPerSample = QCOMAUD_BITS_PER_SAMPLE;
        out->WaveFormatExt.dwChannelMask               = KSAUDIO_SPEAKER_STEREO;
        out->WaveFormatExt.SubFormat                   = g_GuidSubPcm;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) GetDeviceDescription(_Out_ PDEVICE_DESCRIPTION DeviceDescription) {
        UNREFERENCED_PARAMETER(DeviceDescription);
        return STATUS_NOT_SUPPORTED;
    }

    STDMETHODIMP_(NTSTATUS) NewStream(
        _Out_ PMINIPORTWAVERTSTREAM *Stream, _In_ PPORTWAVERTSTREAM PortStream,
        _In_ ULONG Pin, _In_ BOOLEAN Capture, _In_ PKSDATAFORMAT DataFormat
    ) {
        if (!Stream || !PortStream || Pin != 1U || !Capture) return STATUS_INVALID_PARAMETER;
        *Stream = NULL;
        CMicWaveRTStream *s = CMicWaveRTStream::Create(m_Hw, PortStream);
        if (!s) return STATUS_INSUFFICIENT_RESOURCES;
        NTSTATUS st = s->SetFormat(DataFormat);
        if (!NT_SUCCESS(st)) { s->Release(); return st; }
        *Stream = s;
        return STATUS_SUCCESS;
    }
};

static NTSTATUS MicTopoPropVolume(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        const ULONG fullSize = sizeof(KSPROPERTY_DESCRIPTION) + sizeof(KSPROPERTY_MEMBERSHEADER) +
                               (QCOMAUD_CHANNELS * sizeof(KSPROPERTY_STEPPING_LONG));
        if (Req->ValueSize == 0U) { Req->ValueSize = fullSize; return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags        = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize    = fullSize;
            desc->PropTypeSet.Set    = g_GuidPropTypeGen;
            desc->PropTypeSet.Id     = VT_I4;
            desc->PropTypeSet.Flags  = 0U;
            desc->MembersListCount   = 1U;
            desc->Reserved           = 0U;
            if (Req->ValueSize >= fullSize) {
                PKSPROPERTY_MEMBERSHEADER mh = (PKSPROPERTY_MEMBERSHEADER)(desc + 1);
                mh->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
                mh->MembersSize  = sizeof(KSPROPERTY_STEPPING_LONG);
                mh->MembersCount = QCOMAUD_CHANNELS;
                mh->Flags        = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL;
                PKSPROPERTY_STEPPING_LONG rng = (PKSPROPERTY_STEPPING_LONG)(mh + 1);
                for (ULONG i = 0U; i < QCOMAUD_CHANNELS; i++) {
                    rng[i].SteppingDelta        = (ULONG)QCOMAUD_MIC_VOL_STEP_DB_FIXED;
                    rng[i].Reserved             = 0U;
                    rng[i].Bounds.SignedMinimum = QCOMAUD_MIC_VOL_MIN_DB_FIXED;
                    rng[i].Bounds.SignedMaximum = QCOMAUD_MIC_VOL_MAX_DB_FIXED;
                }
                Req->ValueSize = fullSize;
            } else {
                Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            }
            return STATUS_SUCCESS;
        }
        Req->ValueSize = fullSize;
        return STATUS_BUFFER_TOO_SMALL;
    }
    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)QCOMAUD_CHANNELS) return STATUS_INVALID_PARAMETER;
    if (Req->ValueSize < sizeof(LONG) || !Req->Value) { Req->ValueSize = sizeof(LONG); return STATUS_BUFFER_TOO_SMALL; }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PLONG)Req->Value = QcomAudHwCapGetVolume(g_Hw, ch);
        Req->ValueSize = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        QcomAudHwCapSetVolume(g_Hw, ch, *(PLONG)Req->Value);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS MicTopoPropMute(_In_ PPCPROPERTY_REQUEST Req) {
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize == 0U) { Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION); return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize == sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && Req->Value) {
            PKSPROPERTY_DESCRIPTION desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            desc->AccessFlags        = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            desc->DescriptionSize    = sizeof(KSPROPERTY_DESCRIPTION);
            desc->PropTypeSet.Set    = g_GuidPropTypeGen;
            desc->PropTypeSet.Id     = VT_BOOL;
            desc->PropTypeSet.Flags  = 0U;
            desc->MembersListCount   = 0U;
            desc->Reserved           = 0U;
            Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_BUFFER_TOO_SMALL;
    }
    LONG ch = (Req->InstanceSize >= sizeof(LONG) && Req->Instance) ? *(PLONG)Req->Instance : -1;
    if (ch < -1 || ch >= (LONG)QCOMAUD_CHANNELS) return STATUS_INVALID_PARAMETER;
    if (Req->ValueSize < sizeof(BOOL) || !Req->Value) { Req->ValueSize = sizeof(BOOL); return STATUS_BUFFER_TOO_SMALL; }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PBOOL)Req->Value = QcomAudHwCapGetMute(g_Hw, ch) ? TRUE : FALSE;
        Req->ValueSize = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        QcomAudHwCapSetMute(g_Hw, ch, (*(PBOOL)Req->Value != 0) ? TRUE : FALSE);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS MicTopoPropJackDescription(_In_ PPCPROPERTY_REQUEST Req) {
    ULONG pinId = (Req->InstanceSize >= sizeof(ULONG) && Req->Instance) ? *(PULONG)Req->Instance : (ULONG)-1;
    if (pinId != 0U) return STATUS_INVALID_PARAMETER;
    const ULONG needSize = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG) && Req->Value) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize == 0U) { Req->ValueSize = needSize; return STATUS_BUFFER_OVERFLOW; }
        if (Req->ValueSize < needSize || !Req->Value) { Req->ValueSize = needSize; return STATUS_BUFFER_TOO_SMALL; }
        PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)Req->Value;
        mi->Size = needSize; mi->Count = 1U;
        PKSJACK_DESCRIPTION jd = (PKSJACK_DESCRIPTION)(mi + 1);
        jd->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        jd->Color          = 0U;
        jd->ConnectionType = eConnTypeAtapiInternal;
        jd->GeoLocation    = eGeoLocTop;
        jd->GenLocation    = eGenLocPrimaryBox;
        jd->PortConnection = ePortConnIntegratedDevice;
        jd->IsConnected    = TRUE;
        Req->ValueSize     = needSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static const PCPROPERTY_ITEM g_MicTopoVolProps[] = {
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_VOLUMELEVEL, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, MicTopoPropVolume },
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_CPU_RESOURCES, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropCpuResources }
};
static const PCAUTOMATION_TABLE g_MicTopoVolAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_MicTopoVolProps), g_MicTopoVolProps, 0, 0, NULL, 0, 0, NULL, 0
};
static const PCPROPERTY_ITEM g_MicTopoMuteProps[] = {
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_MUTE, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, MicTopoPropMute },
    { &g_GuidPropAudio, KSPROPERTY_AUDIO_CPU_RESOURCES, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, TopoPropCpuResources }
};
static const PCAUTOMATION_TABLE g_MicTopoMuteAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_MicTopoMuteProps), g_MicTopoMuteProps, 0, 0, NULL, 0, 0, NULL, 0
};
static const PCPROPERTY_ITEM g_MicTopoFilterProps[] = {
    { &g_GuidPropJack, KSPROPERTY_JACK_DESCRIPTION, PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, MicTopoPropJackDescription }
};
static const PCAUTOMATION_TABLE g_MicTopoFilterAuto = {
    sizeof(PCPROPERTY_ITEM), RTL_NUMBER_OF(g_MicTopoFilterProps), g_MicTopoFilterProps, 0, 0, NULL, 0, 0, NULL, 0
};

static const PCPIN_DESCRIPTOR g_MicTopoPins[] = {
    /* Pin 0: Physical Internal Microphone Input */
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
            &g_GuidNodeMicrophone, NULL, 0
        }
    },
    /* Pin 1: Bridge Out -> WaveMic Pin 0 */
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            RTL_NUMBER_OF(g_AnalogBridgeRanges), g_AnalogBridgeRanges,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
            &g_GuidCatAudio, NULL, 0
        }
    }
};

static const PCNODE_DESCRIPTOR g_MicTopoNodes[] = {
    { 0, &g_MicTopoVolAuto,  &g_GuidNodeVolume, NULL },
    { 0, &g_MicTopoMuteAuto, &g_GuidNodeMute,   NULL }
};

static PCFILTER_DESCRIPTOR g_MicTopoFilterDesc = {
    0, &g_MicTopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR), RTL_NUMBER_OF(g_MicTopoPins), g_MicTopoPins,
    sizeof(PCNODE_DESCRIPTOR), RTL_NUMBER_OF(g_MicTopoNodes), g_MicTopoNodes,
    RTL_NUMBER_OF(g_TopoConnections), g_TopoConnections,
    RTL_NUMBER_OF(g_TopoCategories), g_TopoCategories
};

class CMicTopologyMiniport : public CUnknownBase<CMicTopologyMiniport, IMiniportTopology> {
private:
    PPORTTOPOLOGY m_Port;
public:
    CMicTopologyMiniport() : m_Port(NULL) {}
    ~CMicTopologyMiniport() { if (m_Port) { m_Port->Release(); m_Port = NULL; } }
    bool MatchesIID(REFIID iid) const {
        return IsEqualGUIDAligned(iid, IID_IMiniport) || IsEqualGUIDAligned(iid, IID_IMiniportTopology);
    }
    STDMETHODIMP_(NTSTATUS) Init(_In_ PUNKNOWN UnknownAdapter, _In_ PRESOURCELIST ResourceList, _In_ PPORTTOPOLOGY Port) {
        UNREFERENCED_PARAMETER(UnknownAdapter); UNREFERENCED_PARAMETER(ResourceList);
        if (!Port) return STATUS_INVALID_PARAMETER;
        m_Port = Port; m_Port->AddRef();
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description) {
        if (!Description) return STATUS_INVALID_PARAMETER;
        *Description = &g_MicTopoFilterDesc;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(
        _In_ ULONG PinId, _In_ PKSDATARANGE DataRange, _In_ PKSDATARANGE MatchingDataRange,
        _In_ ULONG OutputBufferLength, _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
        _Out_ PULONG ResultantFormatLength
    ) {
        UNREFERENCED_PARAMETER(PinId); UNREFERENCED_PARAMETER(DataRange); UNREFERENCED_PARAMETER(MatchingDataRange);
        UNREFERENCED_PARAMETER(OutputBufferLength); UNREFERENCED_PARAMETER(ResultantFormat); UNREFERENCED_PARAMETER(ResultantFormatLength);
        return STATUS_NOT_IMPLEMENTED;
    }
};

/* ============================================================================
 * Adapter StartDevice, AddDevice, PnP Cleanup, and DriverEntry
 * ========================================================================== */
static NTSTATUS QcomAudioStartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP           Irp,
    _In_ PRESOURCELIST  ResourceList
) {
    UNREFERENCED_PARAMETER(Irp);
    NTSTATUS st = STATUS_SUCCESS;

    if (!g_Hw) {
        st = QcomAudHwCreate(&g_Hw);
        if (!NT_SUCCESS(st)) {
            return st;
        }
    }

    /* Optional SM8550 IPCC LPASS GLink+SMP2P hardware interrupt (GSIV 0x105) if exposed by ACPI AUD0 */
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR irqDesc =
            ResourceList ? ResourceList->FindTranslatedEntry(CmResourceTypeInterrupt, 0) : NULL;
        (void)QcomAudHwAttachIpccIrq(g_Hw, irqDesc);
    }

    PPORT pWavePort    = NULL;
    PPORT pTopoPort    = NULL;
    PPORT pDpWavePort  = NULL;
    PPORT pDpTopoPort  = NULL;
    PPORT pMicWavePort = NULL;
    PPORT pMicTopoPort = NULL;
    CSHENGWaveRTMiniport   *pWaveMini    = NULL;
    CSHENGTopologyMiniport *pTopoMini    = NULL;
    CDpWaveRTMiniport      *pDpWaveMini  = NULL;
    CDpTopologyMiniport    *pDpTopoMini  = NULL;
    CMicWaveRTMiniport     *pMicWaveMini = NULL;
    CMicTopologyMiniport   *pMicTopoMini = NULL;

    /* 1. Built-in 6-Speaker AudioReach WaveRT subdevice ("WaveSpeaker") */
    st = PcNewPort(&pWavePort, CLSID_PortWaveRT);
    if (!NT_SUCCESS(st)) goto cleanup;
    pWaveMini = CSHENGWaveRTMiniport::Create(g_Hw);
    if (!pWaveMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pWavePort->Init(DeviceObject, Irp, pWaveMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"WaveSpeaker", pWavePort);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 2. Built-in 6-Speaker Topology subdevice ("TopoSpeaker") */
    st = PcNewPort(&pTopoPort, CLSID_PortTopology);
    if (!NT_SUCCESS(st)) goto cleanup;
    pTopoMini = CSHENGTopologyMiniport::Create();
    if (!pTopoMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pTopoPort->Init(DeviceObject, Irp, pTopoMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"TopoSpeaker", pTopoPort);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 3. Physical connection: WaveSpeaker Pin 1 -> TopoSpeaker Pin 0 */
    st = PcRegisterPhysicalConnection(DeviceObject, pWavePort, 1U, pTopoPort, 0U);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 4. DisplayPort Audio (SM8550 DP0) WaveRT subdevice ("WaveDP") */
    st = PcNewPort(&pDpWavePort, CLSID_PortWaveRT);
    if (!NT_SUCCESS(st)) goto cleanup;
    pDpWaveMini = CDpWaveRTMiniport::Create();
    if (!pDpWaveMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pDpWavePort->Init(DeviceObject, Irp, pDpWaveMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"WaveDP", pDpWavePort);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 5. DisplayPort Audio (SM8550 DP0) Topology subdevice ("TopoDP") */
    st = PcNewPort(&pDpTopoPort, CLSID_PortTopology);
    if (!NT_SUCCESS(st)) goto cleanup;
    pDpTopoMini = CDpTopologyMiniport::Create();
    if (!pDpTopoMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pDpTopoPort->Init(DeviceObject, Irp, pDpTopoMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"TopoDP", pDpTopoPort);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 6. Physical connection: WaveDP Pin 1 -> TopoDP Pin 0 */
    st = PcRegisterPhysicalConnection(DeviceObject, pDpWavePort, 1U, pDpTopoPort, 0U);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 7. Internal Stereo Microphone (WCD9380 + SoundWire TX + TX_CODEC_DMA_TX_3) WaveRT ("WaveMic") */
    st = PcNewPort(&pMicWavePort, CLSID_PortWaveRT);
    if (!NT_SUCCESS(st)) goto cleanup;
    pMicWaveMini = CMicWaveRTMiniport::Create(g_Hw);
    if (!pMicWaveMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pMicWavePort->Init(DeviceObject, Irp, pMicWaveMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"WaveMic", pMicWavePort);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 8. Internal Stereo Microphone Topology ("TopoMic") */
    st = PcNewPort(&pMicTopoPort, CLSID_PortTopology);
    if (!NT_SUCCESS(st)) goto cleanup;
    pMicTopoMini = CMicTopologyMiniport::Create();
    if (!pMicTopoMini) { st = STATUS_INSUFFICIENT_RESOURCES; goto cleanup; }
    st = pMicTopoPort->Init(DeviceObject, Irp, pMicTopoMini, NULL, ResourceList);
    if (!NT_SUCCESS(st)) goto cleanup;
    st = PcRegisterSubdevice(DeviceObject, L"TopoMic", pMicTopoPort);
    if (!NT_SUCCESS(st)) goto cleanup;

    /* 9. Physical connection (Capture): TopoMic Pin 1 -> WaveMic Pin 0 */
    st = PcRegisterPhysicalConnection(DeviceObject, pMicTopoPort, 1U, pMicWavePort, 0U);
    if (!NT_SUCCESS(st)) goto cleanup;

    QcomAudLogFmt("[DRV] StartDevice registered WaveSpeaker+TopoSpeaker, WaveDP+TopoDP, AND WaveMic+TopoMic OK!\r\n");
    QcomAudLogFlush();

cleanup:
    if (pMicTopoMini) pMicTopoMini->Release();
    if (pMicWaveMini) pMicWaveMini->Release();
    if (pMicTopoPort) pMicTopoPort->Release();
    if (pMicWavePort) pMicWavePort->Release();
    if (pDpTopoMini) pDpTopoMini->Release();
    if (pDpWaveMini) pDpWaveMini->Release();
    if (pDpTopoPort) pDpTopoPort->Release();
    if (pDpWavePort) pDpWavePort->Release();
    if (pTopoMini)   pTopoMini->Release();
    if (pWaveMini)   pWaveMini->Release();
    if (pTopoPort)   pTopoPort->Release();
    if (pWavePort)   pWavePort->Release();
    if (!NT_SUCCESS(st)) {
        QcomAudLogFmt("[DRV] StartDevice failed st=0x%08x\r\n", st);
        QcomAudLogFlush();
    }
    return st;
}

static NTSTATUS QcomAudioAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
) {
    return PcAddAdapterDevice(DriverObject, PhysicalDeviceObject, QcomAudioStartDevice, 8U, 0U);
}

static NTSTATUS QcomAudioPnpDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP           Irp
) {
    PIO_STACK_LOCATION isl = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = isl ? isl->MinorFunction : 0U;
    NTSTATUS st = g_PcPnpDispatch ? g_PcPnpDispatch(DeviceObject, Irp) : PcDispatchIrp(DeviceObject, Irp);
    if (minor == IRP_MN_REMOVE_DEVICE && g_Hw) {
        QcomAudHwDestroy(g_Hw);
        g_Hw = NULL;
    }
    return st;
}

static VOID QcomAudioUnload(_In_ PDRIVER_OBJECT DriverObject) {
    if (g_Hw) {
        QcomAudHwDestroy(g_Hw);
        g_Hw = NULL;
    }
    if (g_PcUnload) {
        g_PcUnload(DriverObject);
    }
}

extern "C" NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath
) {
    NTSTATUS st = PcInitializeAdapterDriver(DriverObject, RegistryPath, QcomAudioAddDevice);
    if (NT_SUCCESS(st)) {
        g_PcPnpDispatch = DriverObject->MajorFunction[IRP_MJ_PNP];
        DriverObject->MajorFunction[IRP_MJ_PNP] = QcomAudioPnpDispatch;
        g_PcUnload = DriverObject->DriverUnload;
        DriverObject->DriverUnload = QcomAudioUnload;
    }
    return st;
}
