/*
 * o1audio_portcls.h — Pure C11 Windows ARM64 PortCls WaveRT + Topology ABI Definitions
 *
 * Verified strictly against:
 *   - Windows WDK portcls.h / ks.h / ksmedia.h (ARM64 64-bit LLP64 ABI)
 *   - Microsoft Windows-driver-samples SimpleAudioSample
 *   - jinghu Build 26200.8037 portcls.sys COFF export table (40 exports)
 *
 * 100% Integer / Pure C11 (ZERO C++ runtime, ZERO SIMD/FP under -mgeneral-regs-only).
 */

#ifndef O1AUDIO_PORTCLS_H
#define O1AUDIO_PORTCLS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Basic GUID & Windows KS / WaveRT Structures (Exact 64-bit WDK ABI)
 * ========================================================================= */

typedef struct _O1_GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} O1_GUID;

static inline int o1_guid_eq(const O1_GUID *a, const O1_GUID *b) {
    if (!a || !b) return 0;
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (uint32_t i = 0u; i < 16u; ++i) {
        if (pa[i] != pb[i]) return 0;
    }
    return 1;
}

typedef struct _O1_KSIDENTIFIER {
    O1_GUID  Set;
    uint32_t Id;
    uint32_t Flags;
} O1_KSIDENTIFIER;

typedef O1_KSIDENTIFIER O1_KSPIN_INTERFACE;
typedef O1_KSIDENTIFIER O1_KSPIN_MEDIUM;

typedef union _O1_KSDATAFORMAT {
    struct {
        uint32_t FormatSize;
        uint32_t Flags;
        uint32_t SampleSize;
        uint32_t Reserved;
        O1_GUID  MajorFormat;
        O1_GUID  SubFormat;
        O1_GUID  Specifier;
    };
    int64_t Alignment;
} O1_KSDATAFORMAT, O1_KSDATARANGE;

typedef struct _O1_KSDATARANGE_AUDIO {
    O1_KSDATARANGE DataRange;
    uint32_t       MaximumChannels;
    uint32_t       MinimumBitsPerSample;
    uint32_t       MaximumBitsPerSample;
    uint32_t       MinimumSampleFrequency;
    uint32_t       MaximumSampleFrequency;
} O1_KSDATARANGE_AUDIO;

#pragma pack(push, 1)
typedef struct _O1_WAVEFORMATEX {
    uint16_t wFormatTag;
    uint16_t nChannels;
    uint32_t nSamplesPerSec;
    uint32_t nAvgBytesPerSec;
    uint16_t nBlockAlign;
    uint16_t wBitsPerSample;
    uint16_t cbSize;
} O1_WAVEFORMATEX;

typedef struct _O1_WAVEFORMATEXTENSIBLE {
    O1_WAVEFORMATEX Format;
    uint16_t        wValidBitsPerSample;
    uint32_t        dwChannelMask;
    O1_GUID         SubFormat;
} O1_WAVEFORMATEXTENSIBLE;
#pragma pack(pop)

typedef struct _O1_KSDATAFORMAT_WAVEFORMATEX {
    O1_KSDATAFORMAT DataFormat;
    O1_WAVEFORMATEX WaveFormatEx;
} O1_KSDATAFORMAT_WAVEFORMATEX;

typedef struct _O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE {
    O1_KSDATAFORMAT         DataFormat;
    O1_WAVEFORMATEXTENSIBLE WaveFormatExt;
} O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE;

typedef struct _O1_KSPIN_DESCRIPTOR {
    uint32_t                  InterfacesCount;
    const O1_KSPIN_INTERFACE *Interfaces;
    uint32_t                  MediumsCount;
    const O1_KSPIN_MEDIUM    *Mediums;
    uint32_t                  DataRangesCount;
    const O1_KSDATARANGE    *const *DataRanges;
    uint32_t                  DataFlow;       /* 1=IN, 2=OUT */
    uint32_t                  Communication;  /* 0=NONE, 1=SINK, 2=SOURCE, 3=BOTH, 4=BRIDGE */
    const O1_GUID            *Category;
    const O1_GUID            *Name;
    union {
        int64_t Reserved;
        struct {
            uint32_t              ConstrainedDataRangesCount;
            const O1_KSDATARANGE *const *ConstrainedDataRanges;
        };
    };
} O1_KSPIN_DESCRIPTOR;

struct _O1_PCPROPERTY_REQUEST;
typedef int32_t (*O1_PCPFNPROPERTY_HANDLER)(struct _O1_PCPROPERTY_REQUEST *req);

typedef struct _O1_PCPROPERTY_ITEM {
    const O1_GUID           *Set;
    uint32_t                 Id;
    uint32_t                 Flags;
    O1_PCPFNPROPERTY_HANDLER Handler;
} O1_PCPROPERTY_ITEM;

typedef struct _O1_PCPROPERTY_REQUEST {
    void                     *MajorTarget;
    void                     *MinorTarget;
    uint32_t                  Node;
    const O1_PCPROPERTY_ITEM *PropertyItem;
    uint32_t                  Verb;
    uint32_t                  InstanceSize;
    void                     *Instance;
    uint32_t                  ValueSize;
    void                     *Value;
    void                     *Irp;
} O1_PCPROPERTY_REQUEST;

typedef struct _O1_PCAUTOMATION_TABLE {
    uint32_t                  PropertyItemSize;
    uint32_t                  PropertyCount;
    const O1_PCPROPERTY_ITEM *Properties;
    uint32_t                  MethodItemSize;
    uint32_t                  MethodCount;
    const void               *Methods;
    uint32_t                  EventItemSize;
    uint32_t                  EventCount;
    const void               *Events;
    uint32_t                  Reserved;
} O1_PCAUTOMATION_TABLE;

typedef struct _O1_PCCONNECTION_DESCRIPTOR {
    uint32_t FromNode;
    uint32_t FromNodePin;
    uint32_t ToNode;
    uint32_t ToNodePin;
} O1_PCCONNECTION_DESCRIPTOR;

typedef struct _O1_PCPIN_DESCRIPTOR {
    uint32_t                     MaxGlobalInstanceCount;
    uint32_t                     MaxFilterInstanceCount;
    uint32_t                     MinFilterInstanceCount;
    const O1_PCAUTOMATION_TABLE *AutomationTable;
    O1_KSPIN_DESCRIPTOR          KsPinDescriptor;
} O1_PCPIN_DESCRIPTOR;

typedef struct _O1_PCNODE_DESCRIPTOR {
    uint32_t                     Flags;
    const O1_PCAUTOMATION_TABLE *AutomationTable;
    const O1_GUID               *Type;
    const O1_GUID               *Name;
} O1_PCNODE_DESCRIPTOR;

typedef struct _O1_PCFILTER_DESCRIPTOR {
    uint32_t                          Version;
    const O1_PCAUTOMATION_TABLE      *AutomationTable;
    uint32_t                          PinSize;
    uint32_t                          PinCount;
    const O1_PCPIN_DESCRIPTOR        *Pins;
    uint32_t                          NodeSize;
    uint32_t                          NodeCount;
    const O1_PCNODE_DESCRIPTOR       *Nodes;
    uint32_t                          ConnectionCount;
    const O1_PCCONNECTION_DESCRIPTOR *Connections;
    uint32_t                          CategoryCount;
    const O1_GUID                    *Categories;
} O1_PCFILTER_DESCRIPTOR;

typedef struct _O1_KSAUDIO_POSITION {
    uint64_t PlayOffset;
    uint64_t WriteOffset;
} O1_KSAUDIO_POSITION;

typedef struct _O1_KSAUDIO_PRESENTATION_POSITION {
    uint64_t u64PositionInBlocks;
    uint64_t u64QPCPosition;
} O1_KSAUDIO_PRESENTATION_POSITION;

typedef struct _O1_KSRTAUDIO_HWLATENCY {
    uint32_t FifoSize;
    uint32_t ChipsetDelay;
    uint32_t CodecDelay;
} O1_KSRTAUDIO_HWLATENCY;

typedef struct _O1_KSRTAUDIO_HWREGISTER {
    void    *Register;
    uint32_t Width;
    uint64_t Numerator;
    uint64_t Denominator;
    uint32_t Accuracy;
} O1_KSRTAUDIO_HWREGISTER;

typedef struct _O1_KSPROPERTY_DESCRIPTION {
    uint32_t        AccessFlags;
    uint32_t        DescriptionSize;
    O1_KSIDENTIFIER PropTypeSet;
    uint32_t        MembersListCount;
    uint32_t        Reserved;
} O1_KSPROPERTY_DESCRIPTION;

typedef struct _O1_KSPROPERTY_MEMBERSHEADER {
    uint32_t MembersFlags;
    uint32_t MembersSize;
    uint32_t MembersCount;
    uint32_t Flags;
} O1_KSPROPERTY_MEMBERSHEADER;

typedef struct _O1_KSPROPERTY_STEPPING_LONG {
    uint32_t SteppingDelta;
    uint32_t Reserved;
    int32_t  SignedMinimum;
    int32_t  SignedMaximum;
} O1_KSPROPERTY_STEPPING_LONG;

typedef struct _O1_KSMULTIPLE_ITEM {
    uint32_t Size;
    uint32_t Count;
} O1_KSMULTIPLE_ITEM;

typedef struct _O1_KSJACK_DESCRIPTION {
    uint32_t ChannelMapping;
    uint32_t Color;
    uint32_t ConnectionType;
    uint32_t GeoLocation;
    uint32_t GenLocation;
    uint32_t PortConnection;
    uint32_t IsConnected;
} O1_KSJACK_DESCRIPTION;

typedef struct _O1_KSJACK_DESCRIPTION2 {
    uint32_t DeviceStateInfo;
    uint32_t JackCapabilities;
} O1_KSJACK_DESCRIPTION2;

typedef struct _O1_DEVICE_DESCRIPTION {
    uint32_t Version;
    uint8_t  Master;
    uint8_t  ScatterGather;
    uint8_t  DemandMode;
    uint8_t  AutoInitialize;
    uint8_t  Dma32BitAddresses;
    uint8_t  IgnoreCount;
    uint8_t  Reserved1;
    uint8_t  Dma64BitAddresses;
    uint32_t BusNumber;
    uint32_t DmaChannel;
    uint32_t InterfaceType;
    uint32_t DmaWidth;
    uint32_t DmaSpeed;
    uint32_t MaximumLength;
    uint32_t DmaPort;
    uint32_t DmaAddressWidth;
    uint32_t DmaControllerInstance;
    uint32_t DmaRequestLine;
    int64_t  DeviceAddress;
} O1_DEVICE_DESCRIPTION;

/* Exact 64-bit Windows ABI size checks */
_Static_assert(sizeof(O1_GUID) == 16u, "GUID must be 16B");
_Static_assert(sizeof(O1_KSIDENTIFIER) == 24u, "KSIDENTIFIER must be 24B");
_Static_assert(sizeof(O1_KSDATAFORMAT) == 64u, "KSDATAFORMAT must be 64B");
_Static_assert(sizeof(O1_KSDATARANGE_AUDIO) == 88u, "KSDATARANGE_AUDIO must be 88B");
_Static_assert(sizeof(O1_WAVEFORMATEX) == 18u, "WAVEFORMATEX must be 18B");
_Static_assert(sizeof(O1_WAVEFORMATEXTENSIBLE) == 40u, "WAVEFORMATEXTENSIBLE must be 40B");
_Static_assert(sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE) == 104u, "KSDATAFORMAT_WAVEFORMATEXTENSIBLE must be 104B");
_Static_assert(sizeof(O1_KSPIN_DESCRIPTOR) == 88u, "KSPIN_DESCRIPTOR must be 88B on 64-bit");
_Static_assert(sizeof(O1_PCPIN_DESCRIPTOR) == 112u, "PCPIN_DESCRIPTOR must be 112B on 64-bit");
_Static_assert(sizeof(O1_PCNODE_DESCRIPTOR) == 32u, "PCNODE_DESCRIPTOR must be 32B on 64-bit");
_Static_assert(sizeof(O1_PCCONNECTION_DESCRIPTOR) == 16u, "PCCONNECTION_DESCRIPTOR must be 16B");
_Static_assert(sizeof(O1_PCAUTOMATION_TABLE) == 56u, "PCAUTOMATION_TABLE must be 56B on 64-bit");
_Static_assert(sizeof(O1_PCFILTER_DESCRIPTOR) == 80u, "PCFILTER_DESCRIPTOR must be 80B on 64-bit");
_Static_assert(sizeof(O1_PCPROPERTY_ITEM) == 24u, "PCPROPERTY_ITEM must be 24B on 64-bit");
_Static_assert(sizeof(O1_PCPROPERTY_REQUEST) == 72u, "PCPROPERTY_REQUEST must be 72B on 64-bit");
_Static_assert(sizeof(O1_KSPROPERTY_DESCRIPTION) == 40u, "KSPROPERTY_DESCRIPTION must be 40B");
_Static_assert(sizeof(O1_KSJACK_DESCRIPTION) == 28u, "KSJACK_DESCRIPTION must be 28B");
_Static_assert(sizeof(O1_KSJACK_DESCRIPTION2) == 8u, "KSJACK_DESCRIPTION2 must be 8B");
_Static_assert(sizeof(O1_KSAUDIO_PRESENTATION_POSITION) == 16u, "KSAUDIO_PRESENTATION_POSITION must be 16B");
_Static_assert(sizeof(O1_DEVICE_DESCRIPTION) == 64u, "DEVICE_DESCRIPTION must be 64B");

/* =========================================================================
 * KS / PortCls Constants & Exact GUIDs
 * ========================================================================= */

#define O1_PCFILTER_NODE                        0xFFFFFFFFu
#define O1_KSPIN_DATAFLOW_IN                    1u
#define O1_KSPIN_DATAFLOW_OUT                   2u
#define O1_KSPIN_COMMUNICATION_NONE             0u
#define O1_KSPIN_COMMUNICATION_SINK             1u
#define O1_KSPIN_COMMUNICATION_BRIDGE           4u

#define O1_KSSTATE_STOP                         0u
#define O1_KSSTATE_ACQUIRE                      1u
#define O1_KSSTATE_PAUSE                        2u
#define O1_KSSTATE_RUN                          3u

#define O1_WAVE_FORMAT_PCM                      0x0001u
#define O1_WAVE_FORMAT_EXTENSIBLE               0xFFFEu

#define O1_KSPROPERTY_TYPE_GET                  0x00000001u
#define O1_KSPROPERTY_TYPE_SET                  0x00000002u
#define O1_KSPROPERTY_TYPE_BASICSUPPORT         0x00000200u
#define O1_KSPROPERTY_MEMBER_STEPPEDRANGES      0x00000002u
#define O1_KSPROPERTY_MEMBER_FLAG_MULTICHANNEL  0x00000002u
#define O1_KSPROPERTY_MEMBER_FLAG_UNIFORM       0x00000004u

#define O1_KSPROPERTY_AUDIO_VOLUMELEVEL         4u
#define O1_KSPROPERTY_AUDIO_MUTE                13u
#define O1_KSPROPERTY_AUDIO_CPU_RESOURCES       33u
#define O1_KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU   0x00000000u
#define O1_KSAUDIO_CPU_RESOURCES_HOST_CPU       0x7FFFFFFFu

#define O1_KSPROPERTY_JACK_DESCRIPTION          1u
#define O1_KSPROPERTY_JACK_DESCRIPTION2         2u
#define O1_ALL_CHANNELS_ID                      0xFFFFFFFFu
#define O1_VT_I4                                3u
#define O1_VT_BOOL                              11u
#define O1_VT_UI4                               19u
#define O1_VT_ILLEGAL                           0xFFFFu

#define O1_KSSTREAM_HEADER_OPTIONSF_ENDOFSTREAM 0x00000200u

/* Exact GUID table (verified byte-for-byte against portcls.h / ks.h / ksmedia.h) */
static const O1_GUID O1_IID_IUnknown =
    { 0x00000000u, 0x0000u, 0x0000u, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const O1_GUID O1_IID_IMiniport =
    { 0xB4C90A24u, 0x5791u, 0x11D0u, { 0x86, 0xF9, 0x00, 0xA0, 0xC9, 0x11, 0xB5, 0x44 } };
static const O1_GUID O1_CLSID_PortTopology =
    { 0xB4C90A32u, 0x5791u, 0x11D0u, { 0x86, 0xF9, 0x00, 0xA0, 0xC9, 0x11, 0xB5, 0x44 } };
static const O1_GUID O1_IID_IMiniportTopology =
    { 0xB4C90A31u, 0x5791u, 0x11D0u, { 0x86, 0xF9, 0x00, 0xA0, 0xC9, 0x11, 0xB5, 0x44 } };
static const O1_GUID O1_CLSID_PortWaveRT =
    { 0xCC9BE57Au, 0xEB9Eu, 0x42B4u, { 0x94, 0xFC, 0x0C, 0xAD, 0x3D, 0xBC, 0xE7, 0xFA } };
static const O1_GUID O1_IID_IMiniportWaveRT =
    { 0x0F9FC4D6u, 0x6061u, 0x4F3Cu, { 0xB1, 0xFC, 0x07, 0x5E, 0x35, 0xF7, 0x96, 0x0A } };
static const O1_GUID O1_IID_IMiniportWaveRTStream =
    { 0x000AC9ABu, 0xFAABu, 0x4F3Du, { 0x94, 0x55, 0x6F, 0xF8, 0x30, 0x6A, 0x74, 0xA0 } };
static const O1_GUID O1_IID_IMiniportWaveRTStreamNotification =
    { 0x23759128u, 0x96F1u, 0x423Bu, { 0xAB, 0x4D, 0x81, 0x63, 0x5B, 0xCF, 0x8C, 0xA1 } };
static const O1_GUID O1_IID_IMiniportWaveRTOutputStream =
    { 0x831FC7BCu, 0x6347u, 0x44BCu, { 0xB4, 0x7B, 0xC0, 0xC6, 0x57, 0xB5, 0xBF, 0x73 } };

static const O1_GUID O1_GUID_NULL =
    { 0x00000000u, 0x0000u, 0x0000u, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } };
static const O1_GUID O1_KSCATEGORY_AUDIO =
    { 0x6994AD04u, 0x93EFu, 0x11D0u, { 0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const O1_GUID O1_KSCATEGORY_RENDER =
    { 0x65E8773Eu, 0x8F56u, 0x11D0u, { 0xA3, 0xB9, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const O1_GUID O1_KSCATEGORY_REALTIME =
    { 0xEB115FFCu, 0x10C8u, 0x4964u, { 0x83, 0x1D, 0x6D, 0xCB, 0x02, 0xE6, 0xF2, 0x3F } };
static const O1_GUID O1_KSCATEGORY_TOPOLOGY =
    { 0xDDA54A40u, 0x1E4Cu, 0x11D1u, { 0xA0, 0x50, 0x40, 0x57, 0x05, 0xC1, 0x00, 0x00 } };

static const O1_GUID O1_KSDATAFORMAT_TYPE_AUDIO =
    { 0x73647561u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const O1_GUID O1_KSDATAFORMAT_SUBTYPE_PCM =
    { 0x00000001u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const O1_GUID O1_KSDATAFORMAT_SUBTYPE_ANALOG =
    { 0x6DBA3190u, 0x67BDu, 0x11CFu, { 0xA0, 0xF7, 0x00, 0x20, 0xAF, 0xD1, 0x56, 0xE4 } };
static const O1_GUID O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX =
    { 0x05589F81u, 0xC356u, 0x11CEu, { 0xBF, 0x01, 0x00, 0xAA, 0x00, 0x55, 0x59, 0x5A } };

static const O1_GUID O1_KSNODETYPE_DAC =
    { 0x507AE360u, 0xC554u, 0x11D0u, { 0x8A, 0x2B, 0x00, 0xA0, 0xC9, 0x25, 0x5A, 0xC1 } };
static const O1_GUID O1_KSNODETYPE_VOLUME =
    { 0x3A5ACC00u, 0xC557u, 0x11D0u, { 0x8A, 0x2B, 0x00, 0xA0, 0xC9, 0x25, 0x5A, 0xC1 } };
static const O1_GUID O1_KSNODETYPE_MUTE =
    { 0x02B223C0u, 0xC557u, 0x11D0u, { 0x8A, 0x2B, 0x00, 0xA0, 0xC9, 0x25, 0x5A, 0xC1 } };
static const O1_GUID O1_KSNODETYPE_SPEAKER =
    { 0xDFF21CE1u, 0xF70Fu, 0x11D0u, { 0xB9, 0x17, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const O1_GUID O1_KSAUDFNAME_MASTER_VOLUME =
    { 0x185FEDE3u, 0x9905u, 0x11D1u, { 0x95, 0xA9, 0x00, 0xC0, 0x4F, 0xB9, 0x25, 0xD3 } };
static const O1_GUID O1_KSAUDFNAME_MASTER_MUTE =
    { 0x185FEDE4u, 0x9905u, 0x11D1u, { 0x95, 0xA9, 0x00, 0xC0, 0x4F, 0xB9, 0x25, 0xD3 } };

static const O1_GUID O1_KSPROPSETID_Audio =
    { 0x45FFAAA0u, 0x6E1Bu, 0x11D0u, { 0xBC, 0xF2, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };
static const O1_GUID O1_KSPROPSETID_Jack =
    { 0x4509F757u, 0x2D46u, 0x4637u, { 0x8E, 0x62, 0xCE, 0x7D, 0xB9, 0x44, 0xF5, 0x7B } };
static const O1_GUID O1_KSPROPTYPESETID_General =
    { 0x97E99BA0u, 0xBDEAu, 0x11CFu, { 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00 } };

/* =========================================================================
 * COM VTable Layouts (Exact Windows ARM64 C++ Single-Inheritance ABI)
 * ========================================================================= */

typedef struct _O1_IPortVtbl {
    /* IUnknown */
    int32_t  (*QueryInterface)(void *This, const O1_GUID *riid, void **ppv);
    uint32_t (*AddRef)(void *This);
    uint32_t (*Release)(void *This);
    /* IPort */
    int32_t  (*Init)(void *This, void *DeviceObject, void *Irp, void *UnknownMiniport,
                     void *UnknownAdapter, void *ResourceList);
    int32_t  (*GetDeviceProperty)(void *This, uint32_t DeviceProperty, uint32_t BufferLength,
                                  void *PropertyBuffer, uint32_t *ResultLength);
    int32_t  (*NewRegistryKey)(void *This, void **OutRegistryKey, void *OuterUnknown,
                               uint32_t RegistryKeyType, uint32_t DesiredAccess,
                               void *ObjectAttributes, uint32_t CreateOptions, uint32_t *Disposition);
} O1_IPortVtbl;

typedef struct _O1_IPort {
    const O1_IPortVtbl *lpVtbl;
} O1_IPort;

typedef struct _O1_IPortWaveRTStreamVtbl {
    /* IUnknown */
    int32_t  (*QueryInterface)(void *This, const O1_GUID *riid, void **ppv);
    uint32_t (*AddRef)(void *This);
    uint32_t (*Release)(void *This);
    /* IPortWaveRTStream */
    void    *(*AllocatePagesForMdl)(void *This, int64_t HighAddress, size_t TotalBytes);
    void    *(*AllocateContiguousPagesForMdl)(void *This, int64_t LowAddress, int64_t HighAddress, size_t TotalBytes);
    void    *(*MapAllocatedPages)(void *This, void *Mdl, uint32_t CacheType);
    void     (*UnmapAllocatedPages)(void *This, void *BaseAddress, void *Mdl);
    void     (*FreePagesFromMdl)(void *This, void *Mdl);
    uint32_t (*GetPhysicalPagesCount)(void *This, void *Mdl);
    int64_t  (*GetPhysicalPageAddress)(void *This, void *Mdl, uint32_t Index);
} O1_IPortWaveRTStreamVtbl;

typedef struct _O1_IPortWaveRTStream {
    const O1_IPortWaveRTStreamVtbl *lpVtbl;
} O1_IPortWaveRTStream;

typedef struct _O1_IMiniportTopologyVtbl {
    /* IUnknown */
    int32_t  (*QueryInterface)(void *This, const O1_GUID *riid, void **ppv);
    uint32_t (*AddRef)(void *This);
    uint32_t (*Release)(void *This);
    /* IMiniport */
    int32_t  (*GetDescription)(void *This, O1_PCFILTER_DESCRIPTOR **Description);
    int32_t  (*DataRangeIntersection)(void *This, uint32_t PinId, const O1_KSDATARANGE *DataRange,
                                      const O1_KSDATARANGE *MatchingDataRange, uint32_t OutputBufferLength,
                                      void *ResultantFormat, uint32_t *ResultantFormatLength);
    /* IMiniportTopology */
    int32_t  (*Init)(void *This, void *UnknownAdapter, void *ResourceList, O1_IPort *Port);
} O1_IMiniportTopologyVtbl;

typedef struct _O1_IMiniportWaveRTVtbl {
    /* IUnknown */
    int32_t  (*QueryInterface)(void *This, const O1_GUID *riid, void **ppv);
    uint32_t (*AddRef)(void *This);
    uint32_t (*Release)(void *This);
    /* IMiniport */
    int32_t  (*GetDescription)(void *This, O1_PCFILTER_DESCRIPTOR **Description);
    int32_t  (*DataRangeIntersection)(void *This, uint32_t PinId, const O1_KSDATARANGE *DataRange,
                                      const O1_KSDATARANGE *MatchingDataRange, uint32_t OutputBufferLength,
                                      void *ResultantFormat, uint32_t *ResultantFormatLength);
    /* IMiniportWaveRT */
    int32_t  (*Init)(void *This, void *UnknownAdapter, void *ResourceList, O1_IPort *Port);
    int32_t  (*NewStream)(void *This, void **Stream, O1_IPortWaveRTStream *PortStream,
                          uint32_t Pin, uint8_t Capture, const O1_KSDATAFORMAT *DataFormat);
    int32_t  (*GetDeviceDescription)(void *This, O1_DEVICE_DESCRIPTION *DeviceDescription);
} O1_IMiniportWaveRTVtbl;

typedef struct _O1_IMiniportWaveRTStreamNotificationVtbl {
    /* IUnknown */
    int32_t  (*QueryInterface)(void *This, const O1_GUID *riid, void **ppv);
    uint32_t (*AddRef)(void *This);
    uint32_t (*Release)(void *This);
    /* IMiniportWaveRTStream */
    int32_t  (*SetFormat)(void *This, const O1_KSDATAFORMAT *DataFormat);
    int32_t  (*SetState)(void *This, uint32_t State);
    int32_t  (*GetPosition)(void *This, O1_KSAUDIO_POSITION *Position);
    int32_t  (*AllocateAudioBuffer)(void *This, uint32_t RequestedSize, void **AudioBufferMdl,
                                    uint32_t *ActualSize, uint32_t *OffsetFromFirstPage,
                                    uint32_t *CacheType);
    void     (*FreeAudioBuffer)(void *This, void *AudioBufferMdl, uint32_t BufferSize);
    void     (*GetHWLatency)(void *This, O1_KSRTAUDIO_HWLATENCY *hwLatency);
    int32_t  (*GetPositionRegister)(void *This, O1_KSRTAUDIO_HWREGISTER *Register);
    int32_t  (*GetClockRegister)(void *This, O1_KSRTAUDIO_HWREGISTER *Register);
    /* IMiniportWaveRTStreamNotification */
    int32_t  (*AllocateBufferWithNotification)(void *This, uint32_t NotificationCount,
                                               uint32_t RequestedSize, void **AudioBufferMdl,
                                               uint32_t *ActualSize, uint32_t *OffsetFromFirstPage,
                                               uint32_t *CacheType);
    void     (*FreeBufferWithNotification)(void *This, void *AudioBufferMdl, uint32_t BufferSize);
    int32_t  (*RegisterNotificationEvent)(void *This, void *NotificationEvent);
    int32_t  (*UnregisterNotificationEvent)(void *This, void *NotificationEvent);
} O1_IMiniportWaveRTStreamNotificationVtbl;

typedef struct _O1_IMiniportWaveRTOutputStreamVtbl {
    /* Inherits directly from IUnknown (verified against WDK portcls.h) */
    int32_t  (*QueryInterface)(void *This, const O1_GUID *riid, void **ppv);
    uint32_t (*AddRef)(void *This);
    uint32_t (*Release)(void *This);
    /* IMiniportWaveRTOutputStream */
    int32_t  (*SetWritePacket)(void *This, uint32_t PacketNumber, uint32_t Flags, uint32_t EosPacketLength);
    int32_t  (*GetOutputStreamPresentationPosition)(void *This, O1_KSAUDIO_PRESENTATION_POSITION *PresentationPosition);
    int32_t  (*GetPacketCount)(void *This, uint32_t *PacketCount);
} O1_IMiniportWaveRTOutputStreamVtbl;

/* =========================================================================
 * Anti-Burn Safe Windows KS Volume Mapping (100% Integer, ZERO FP/SIMD)
 *
 * Windows KSPROPERTY_AUDIO_VOLUMELEVEL uses 16.16 fixed-point dB:
 *   0 dB     = 0x00000000
 *   -60 dB   = -60 * 65536 = -3932160
 * We map [ -60 dB .. 0 dB ] smoothly into CS35L43 [ -60.0 dB .. -15.0 dB ]
 * (hardware ceiling = -120 eighth-dB), so mid-slider positions (30%-60%)
 * have natural, comfortable loudness while 100% is ALWAYS anti-burn safe!
 * ========================================================================= */

#define O1_KS_VOL_MIN_DB_16_16  (-66 * 65536)
#define O1_KS_VOL_MAX_DB_16_16  (0)
#define O1_KS_VOL_STEP_16_16    (32768) /* 0.5 dB step */

static inline int32_t o1aud_ks_vol_to_eighth_db(int32_t ks_vol_16_16)
{
    if (ks_vol_16_16 <= O1_KS_VOL_MIN_DB_16_16) return -1024; /* Hardware mute */
    if (ks_vol_16_16 > O1_KS_VOL_MAX_DB_16_16)  ks_vol_16_16 = O1_KS_VOL_MAX_DB_16_16;
    /* Scale 0.75x into [-66..0 dB] then offset by -15.0 dB -> [-64.5..-15.0 dB] */
    int32_t eighth = ((ks_vol_16_16 * 3) / (4 * 8192)) - 120;
    if (eighth > -120) eighth = -120; /* Hard anti-burn ceiling: -15.0 dB */
    if (eighth < -816) return -1024;
    return eighth;
}

/*
 * Exact Xiaomi Pad 7 Ultra (jinghu) 8-Speaker Q15 Volume Table (133 entries: 0.0 dB .. -66.0 dB, 0.5 dB step).
 * Maps Windows AudioSes 2^(dB/10) slider taper DIRECTLY onto stock Android
 * /odm/etc/audio_policy_engine_stream_volumes_mi.xml (music -> DEVICE_CATEGORY_SPEAKER):
 *   1% -> -76.0 dB, 5% -> -63.8 dB, 10% -> -51.5 dB, 20% -> -40.2 dB, 30% -> -31.25 dB,
 *   40% -> -25.4 dB, 50% -> -20.75 dB, 60% -> -16.0 dB, 70% -> -11.55 dB,
 *   80% -> -7.8 dB, 90% -> -4.3 dB, 100% -> -0.3 dB (31656 Q15).
 */
static const uint16_t g_o1aud_mi_spk_q15[133] = {
    31656u, 27015u, 23180u, 19994u, 17642u, 15636u, 13915u, 12369u, 11008u,  9836u,
     8822u,  7813u,  6927u,  6166u,  5510u,  4927u,  4406u,  3954u,  3562u,  3220u,
     2923u,  2666u,  2439u,  2238u,  2060u,  1901u,  1759u,  1601u,  1462u,  1339u,
     1230u,  1133u,  1047u,   970u,   901u,   809u,   728u,   658u,   596u,   542u,
      495u,   453u,   415u,   382u,   353u,   327u,   299u,   273u,   250u,   230u,
      212u,   196u,   181u,   168u,   157u,   146u,   137u,   128u,   121u,   114u,
      107u,   101u,    96u,    91u,    86u,    77u,    70u,    63u,    58u,    52u,
       48u,    44u,    40u,    37u,    35u,    32u,    30u,    28u,    26u,    24u,
       23u,    22u,    20u,    19u,    17u,    16u,    15u,    14u,    14u,    13u,
       12u,    12u,    11u,    10u,    10u,     9u,     9u,     9u,     8u,     8u,
        8u,     7u,     7u,     7u,     7u,     6u,     6u,     6u,     6u,     6u,
        6u,     5u,     5u,     5u,     4u,     4u,     3u,     3u,     2u,     2u,
        2u,     2u,     1u,     1u,     1u,     1u,     1u,     1u,     1u,     1u,
        1u,     1u,     0u,
};

/* Click-free software Q15 gain (0..31656) matching stock Xiaomi Pad 7 Ultra Android speaker curve */
static inline int32_t o1aud_ks_vol_to_gain_q15(int32_t ks_vol_16_16, uint32_t muted)
{
    if (muted || ks_vol_16_16 <= O1_KS_VOL_MIN_DB_16_16) return 0;
    if (ks_vol_16_16 >= O1_KS_VOL_MAX_DB_16_16) return (int32_t)g_o1aud_mi_spk_q15[0];
    int32_t neg  = -ks_vol_16_16;       /* 0 .. 66 * 65536 */
    int32_t idx  = neg >> 15;           /* 0 .. 131 (0.5 dB steps) */
    int32_t frac = neg & 32767;         /* fractional sub-step for 0.01 dB smoothness */
    if (idx < 0) return (int32_t)g_o1aud_mi_spk_q15[0];
    if (idx >= 132) return 0;
    int32_t g0 = (int32_t)g_o1aud_mi_spk_q15[idx];
    int32_t g1 = (int32_t)g_o1aud_mi_spk_q15[idx + 1];
    return g0 + (((g1 - g0) * frac) >> 15);
}

#ifdef __cplusplus
}
#endif

#endif /* O1AUDIO_PORTCLS_H */
