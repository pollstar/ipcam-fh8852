#ifndef _ISP_COMMON_H_
#define _ISP_COMMON_H_

#include "types/type_def.h"
#include "types/bufCtrl.h"

#ifdef __cplusplus
#if __cplusplus
extern "C" {
#endif
#endif /* __cplusplus */
#pragma pack(4)

#define MALLOCED_MEM_BASE_ISP (0)

#define MALLOCED_MEM_ISPPPKG (0)
#define MALLOCED_MEM_ISPFPKG (1)
#define MALLOCED_MEM_ISPFPKG_L (2)
#define MALLOCED_MEM_ISPFPKG_L2 (4)
#define MALLOCED_MEM_ISPFPKG_L3 (5)

#define MALLOCED_MEM_DRV (3)

#define GAIN_NODES 12


typedef int (*ispInitCfgCallback)(void);
typedef int (*ispIntCallback)(void);
void ispTrace_FunctionName(const char* func);

/**|SYSTEM CONTROL|**/
typedef enum _ISP_BAYER_TYPE_S_ {
    BAYER_RGGB = 0x0, // RGGB color pattern
    BAYER_GRBG = 0x1, // GRBG color pattern
    BAYER_BGGR = 0x2, // BGGR color pattern
    BAYER_GBRG = 0x3, // GBRG color pattern
    ISP_BAYER_TYPE_DUMMY=0xffffffff,
} ISP_BAYER_TYPE;

typedef enum _TAB_COLOR_CODE {
    CC_R  = 0,
    CC_GR = 1,
    CC_B  = 2,
    CC_GB = 3,
    TAB_COLOR_CODE_DUMMY =0xffffffff,
} TAB_COLOR_CODE;

typedef enum _CURVE_TYPE_ {
    CURVE_BUILTIN     = 0x1, // Select the built-in curve
    CURVE_USER_DEFINE = 0x2, // Select a user-defined curve
    CURVE_TYPE_DUMMY  =0xffffffff,
} CURVE_TYPE;

typedef enum _FRAME_TYPE_ {
    FRAME_LINEAR = 0x0,
    FRAME_WDR_SHORT = 0x1,
    FRAME_WDR_LONG  = 0x2,
    FRAME_WDR_MERGED = 0x3,
} FRAME_TYPE;

typedef struct _HW_MODULE_CFG_S{
    FH_UINT32 moduleCfg;  // Module to configure | [ISP_HW_MODULE_LIST]
    FH_BOOL enable;  // Enable switch: 0 = off, 1 = on | [0~1]
} HW_MODULE_CFG;

typedef struct _ISP_VERSION_S_
{
    FH_UINT32 u32SdkVer;        // SDK version | [0~0xffffffff]
    FH_UINT32 FH_UINT32ChipVer; // Chip version | [0~0xffffffff]
    FH_UINT8  u08SdkSubVer;     // SDK subversion | [0~0xff]
    FH_UINT8  u08BuildTime[21]; // SDK build time | [0~0xff]
} ISP_VERSION;

typedef struct _ISP_VI_ATTR_
{
    FH_UINT16      u16WndHeight;   ///<Sensor frame height | [0~0xffff]
    FH_UINT16      u16WndWidth;    /// <Sensor frame width | [0~0xffff]
    FH_UINT16      u16InputHeight; ///<Sensor input image height | [0~0x1fff]
    FH_UINT16      u16InputWidth;  ///<Sensor input image width | [0~0x1fff]
    FH_UINT16      u16OffsetX;     ///<Horizontal crop offset | [0~0xfff]
    FH_UINT16      u16OffsetY;     ///<Vertical crop offset | [0~0xfff]
    FH_UINT16      u16PicHeight;   ///<Processed image height | [0~0x1fff]
    FH_UINT16      u16PicWidth;    ///<Processed image width | [0~0x1fff]
    FH_UINT16      u16FrameRate;   ///<Frame rate | [0~0xffff]
    ISP_BAYER_TYPE enBayerType;    ///Bayer data format | [0~0x3]
} ISP_VI_ATTR_S;

typedef struct _ISP_VI_STAT_S
{
    FH_UINT32 u32IPBIntCnt;   // IPB interrupt count | [0~0xffffffff]
    FH_UINT32 u32IPFIntCnt;   // IPF interrupt count | [0~0xffffffff]
    FH_UINT32 u32FrmRate;     // Current frame rate | [0~0xffffffff]
    FH_UINT32 u32PicWidth;    // Current processed image width | [0~0xffffffff]
    FH_UINT32 u32PicHeight;   // Current processed image height | [0~0xffffffff]
    FH_UINT32 u32IpfOverFlow; // ISP VI overflow interrupt count | [0~0xffffffff]
    FH_UINT32 u32IspErrorSt;  // Error flag, set to 1 when the VI overflow interrupt count exceeds the threshold | [0~1]
} ISP_VI_STAT_S;

typedef struct _ISP_VIGEN_CFG_S
{
    FH_BOOL   bViGenEn;     // VIGEN enable: 0 = off, 1 = on | [0~1]
    FH_UINT32 u32ViAddr;    // DDR start address for a linear or WDR-merged image; size: 1. unmerged short (long) frame = height x width x 1.5; 2. merged frame = height x width x 2 | [0~0xffffffff]
    FH_UINT32 u32LfViAddr;  // DDR start address for the long-frame image; size = height x width x 1.5 | [0~0xffffffff]
    FH_UINT32 u32PicWidth;  // Image width | [0~0xffffffff]
    FH_UINT32 u32PicHeight; // Image height | [0~0xffffffff]
    FH_UINT32 u32FrameWidth;// Frame width | [0~0xffffffff]
    FH_UINT32 u32FrameHeight;// Frame height | [0~0xffffffff]
    ISP_BAYER_TYPE  enBayerType;// Bayer data format | [0~0x3]
    FH_UINT8  u08InputMode; // Input mode: 0 = linear (short frame), 1 = long and short frames, 2 = WDR-merged data | [0~2]
    FH_UINT8  u08FrameCnt;  // Number of frames in multi-image mode (must be greater than 1; otherwise single-image mode) | [0~0xff]
} ISP_VIGEN_CFG;

typedef struct _ISP_RAW_BUF_S
{
    struct mem_desc raw_mem;
    FH_UINT32 frameCnt;
    FRAME_TYPE raw_type;
} ISP_RAW_BUF;

/**|MIRROR|**/
typedef struct mirror_cfg_s
{
    FH_BOOL             bEN;  // Mirror enable switch | [0~1]
    ISP_BAYER_TYPE      normal_bayer;  // Unused member | [0~3]
    ISP_BAYER_TYPE      mirror_bayer;  // Unused member | [0~3]
}MIRROR_CFG_S;

/**|AE|**/
typedef struct _AE_ENABLE_CFG_S_
{
    FH_BOOL bAecEn;          // AE strategy master switch: 0 = off, 1 = on | [0x0-0x1]
    FH_UINT8 u08AeMode;      // Exposure mode (set refresh when updating): 0 = auto, 1 = semi-auto (fix exposure time or gain and adjust the other automatically), 2 = manual | [0x0-0x2]
    FH_BOOL bAscEn;          // Auto shutter (aeMode = 0; set refresh when updating): 0 = retain previous frame's exposure time, 1 = auto exposure time | [0x0-0x1]
    FH_BOOL bMscEn;          // Manual shutter (aeMode = 1; set refresh when updating): 0 = auto exposure time, 1 = exposure time set by mIntt | [0x0-0x1]
    FH_BOOL bAgcEn;          // Auto gain (aeMode = 0; set refresh when updating): 0 = retain previous frame's gain, 1 = auto gain | [0x0-0x1]
    FH_BOOL bMgcEn;          // Manual gain (aeMode = 1; set refresh when updating): 0 = auto gain, 1 = gain set by mAgain and mDgain | [0x0-0x1]
    FH_BOOL bSensUpEn;       // Slow shutter (set refresh when updating): 0 = prohibit frame rate reduction, 1 = allow frame rate reduction to increase shutter time | [0x0-0x1]
    FH_BOOL bIrisEn;         // Auto iris (not currently supported): 0 = off, 1 = on | [0x0-0x1]
    FH_BOOL bInttFineEn;     // Fine shutter: 0 = exposure time in whole lines only, 1 = allow fractional lines using digital gain interpolation | [0x0-0x1]
    FH_BOOL bGainFineEn;     // Fine gain: 0 = sensor gain precision, 1 = allow 1/256 gain precision using digital gain interpolation | [0x0-0x1]
    FH_BOOL bAspeedEn;       // Auto speed control: 0 = speed determined by initSpeed, speed and UExpSpeedBias, 1 = auto speed | [0x0-0x1]
    FH_BOOL bAntiFlickerEn;  // Auto anti-flicker: 0 = off, 1 = on | [0x0-0x1]
    FH_BOOL bAdaptiveEn;     // Adaptive reference brightness: 0 = determined solely by lumaRef, 1 = follows ambient light | [0x0-0x1]
    FH_BOOL bARouteEn;       // Auto exposure route (set refresh when updating): 0 = default route, 1 = manual route | [0x0-0x1]
    FH_BOOL bInttUnitSel;    // Exposure time unit: 0 = us, 1 = lines | [0x0-0x1]
} AE_ENABLE_CFG;

typedef struct _AE_INIT_CFG_S_
{
    FH_UINT8 u08InitSpeed;     // Initial exposure speed | [0x0-0xff]
    FH_UINT32 u32InitExpTime;  // Initial exposure time, unit determined by inttUnitSel; not currently supported | [0x0-0xfffff]
    FH_UINT16 u16InitAgain;    // Initial sensor gain, U.6; not currently supported | [0x40-0xffff]
    FH_UINT16 u16InitDgain;    // Initial ISP gain, U.6; not currently supported | [0x40-0x3ff]
} AE_INIT_CFG;

typedef struct _AE_SPEED_CFG_S_
{
    FH_UINT8 u08GreatChangeZone;  // Large brightness change range | [0x0-0xff]
    FH_UINT8 u08Tolerance;        // Usually no more than 1% of lumaRef, U.4 precision | [0x0-0xff]
    FH_UINT8 u08LightChangeZone;  // Small brightness change range | [0x0-0xff]
    FH_UINT8 u08OverExpLDlyFrm;   // Delay in frames for small overexposure adjustments | [0x0-0xff]
    FH_UINT8 u08UnderExpGDlyFrm;  // Delay in frames for large underexposure adjustments | [0x0-0xff]
    FH_UINT8 u08UnderExpLDlyFrm;  // Delay in frames for small underexposure adjustments | [0x0-0xff]
    FH_UINT8 u08OverExpGDlyFrm;   // Delay in frames for large overexposure adjustments | [0x0-0xff]
    FH_UINT8 u08UExpSpeedBias;    // Speed offset for underexposure adjustments | [0x0-0xff]
    FH_UINT8 u08RunInterval;      // AE interval: 0 = every frame, 1 = every other frame, etc.; usually set to 0 | [0x0-0xf]
    FH_UINT8 u08Speed;            // Exposure speed; smaller values are faster, 0 is fastest | [0x0-0xff]
} AE_SPEED_CFG;

typedef struct _AE_METERING_CFG_S_
{
    FH_UINT8 u08StatSel;         // Statistics mode: 0 = 3x3 blocks, 1 = 16x16 blocks, 2 = histogram | [0x0-0x2]
    FH_UINT8 u08LightMode;       // Brightness metering mode (statSel = 1 or 2): 0 = normal, 1 = highlight priority, 2 = low-light priority | [0x0-0x2]
    FH_UINT8 u08BlockMode;       // Block metering mode (statSel = 0 or 1): 0 = global, 1 = front-light compensation (3x3 only), 2 = backlight compensation (3x3 only), 3 = user-defined | [0x0-0x3]
    FH_UINT8 u08MeteringBlock;   // Effective when blockMode = 1/2: 0 = strongest, 8 = weakest | [0x0-0x8]
    FH_UINT8 u08LumaBoundary;    // Highlight or low-light brightness cutoff (only effective in lightMode) | [0x0-0xff]
    FH_UINT8 u08RoiWeight;       // Influence of highlight or low-light areas on average brightness; higher values increase influence, 0 has no effect (only effective in lightMode) | [0x0-0xff]
    FH_UINT16 u16Sensitivity;    // Brightness sensitivity; higher values increase sensitivity to highlight or low-light areas, U.7 (only effective in lightMode) | [0x0-0xffff]
    FH_UINT8 u08WeightBlk[256];  // Configurable weights for up to 256 windows (only meteringMode = 5 or 7; set refresh when updating) | [0x0-0xf]
} AE_METERING_CFG;

typedef struct _AE_TIMING_CFG_S_
{
    FH_UINT8 u08Intt0Delay;   // Frame delay when configuring T1 intt; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Intt1Delay;   // Frame delay when configuring T2 intt for at least two merged frames; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Intt2Delay;   // Frame delay when configuring T3 intt for at least three merged frames; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Intt3Delay;   // Frame delay when configuring T4 intt for at least four merged frames; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Again0Delay;  // Frame delay when configuring T1 sensor gain; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Again1Delay;  // Frame delay when configuring T2 again for at least two merged frames; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Again2Delay;  // Frame delay when configuring T3 again for at least three merged frames; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08Again3Delay;  // Frame delay when configuring T4 again for at least four merged frames; set refresh when updating | [0x0-0x3]
    FH_UINT8 u08DgainDelay;   // Frame delay when configuring ISP gain; set refresh when updating | [0x0-0xf]
    FH_UINT8 u08SensUpDelay;  // Frame delay when configuring frame structure; set refresh when updating | [0x0-0xf]
} AE_TIMING_CFG;

typedef struct _AE_MANUAL_CFG_S_
{
    FH_UINT32 u32MIntt;   // Manual-mode intt value, unit determined by inttUnitSel | [0x0-0x3ffff]
    FH_UINT16 u16MAgain;  // Manual-mode again value, U.6 | [0x40-0xffff]
    FH_UINT16 u16MDgain;  // Manual-mode Dgain value, U.6 | [0x40-0x3ff]
} AE_MANUAL_CFG;

typedef struct _AE_ANTIFLICKER_CFG_S_
{
    FH_BOOL bAntiFlickerMode;  // Anti-flicker mode: 1 = strong, exposure time follows flicker period; 0 = weak, limit brightness and disable anti-flicker in bright ambient light to avoid severe overexposure | [0x0-0x1]
    FH_UINT16 u16Frequency;    // Anti-flicker frequency | [0x0-0xfff]
    FH_UINT8 u08StabZone;      // Maximum brightness difference for anti-flicker; disable anti-flicker when stabZone+targetLuma<CurrLuma | [0x0-0xff]
} AE_ANTIFLICKER_CFG;

typedef struct _AE_LUMA_CFG_S_
{
    FH_UINT8 u08LumaRefHigh;  // Reference brightness in bright light, effective only when adaptiveEn = 1 and aRouteEn = 0, normalized to 0~255 | [0x0-0xff]
    FH_UINT8 u08LumaRefLow;   // Reference brightness in low light, effective only when adaptiveEn = 1 and aRouteEn = 0, normalized to 0~255 | [0x0-0xff]
    FH_UINT8 u08LumaRef;      // Reference brightness, normalized to 0~255 | [0x0-0xff]
    FH_UINT16 u16EvLow;       // Ambient light intensity in low light, used for reference brightness interpolation when aRouteEn = 0 | [0x0-0xffff]
    FH_UINT16 u16EvNormL;     // Lower ambient light threshold for normal light, used for reference brightness interpolation when aRouteEn = 0 | [0x0-0xffff]
    FH_UINT16 u16EvNormH;     // Upper ambient light threshold for normal light, used for reference brightness interpolation when aRouteEn = 0 | [0x0-0xffff]
    FH_UINT16 u16EvHigh;      // Ambient light intensity in bright light, used for reference brightness interpolation when aRouteEn = 0 | [0x0-0xffff]
} AE_LUMA_CFG;

typedef struct _AE_RANGE_CFG_S_
{
    FH_UINT16 u16InttMin;   // Minimum exposure time, unit set by inttUnitSel; set refresh when updating | [0x0-0xffff]
    FH_UINT32 u32InttMax;   // Maximum exposure time, unit set by inttUnitSel; set refresh when updating | [0x0-0xfffff]
    FH_UINT16 u16AgainMin;  // Minimum sensor gain, U.6; set refresh when updating | [0x40-0xffff]
    FH_UINT16 u16AgainMax;  // Maximum sensor gain, U.6; set refresh when updating | [0x40-0xffff]
    FH_UINT16 u16DgainMin;  // Minimum ISP gain, U.6; set refresh when updating | [0x40-0x3ff]
    FH_UINT16 u16DgainMax;  // Maximum ISP gain, U.6; set refresh when updating | [0x40-0x3ff]
} AE_RANGE_CFG;

typedef struct _AE_DEFAULT_CFG_S_ {
    AE_ENABLE_CFG stAeEnableCfg;            // AE enable configuration | [AE_ENABLE_CFG]
    AE_INIT_CFG stAeInitCfg;                // AE initialization configuration | [AE_INIT_CFG]
    AE_SPEED_CFG stAeSpeedCfg;              // AE speed configuration | [AE_SPEED_CFG]
    AE_METERING_CFG stAeMeteringCfg;        // AE metering configuration | [AE_METERING_CFG]
    AE_TIMING_CFG stAeTimingCfg;            // AE timing configuration | [AE_TIMING_CFG]
    AE_MANUAL_CFG stAeManualCfg;            // AE manual value configuration | [AE_MANUAL_CFG]
    AE_ANTIFLICKER_CFG stAeAntiflickerCfg;  // AE anti-flicker configuration | [AE_ANTIFLICKER_CFG]
    AE_LUMA_CFG stAeLumaCfg;                // AE brightness configuration | [AE_LUMA_CFG]
    AE_RANGE_CFG stAeRangeCfg;              // Minimum and maximum range configuration; set refresh when updating | [AE_RANGE_CFG]
    FH_BOOL bNodeChMode;                    // AE node change mode: 0 = change across nodes, 1 = continuous node changes | [0x0-0x1]
    FH_BOOL bSensUpMode;                    // Slow shutter mode: 0 = stepless continuous frame rate reduction, 1 = discontinuous direct reduction | [0x0-0x1]
    FH_UINT8 u08SensUpPrec;                 // Discontinuous slow shutter frame rate reduction precision; higher values give more steps and greater precision | [0x0-0xf]
    FH_UINT16 u16SensUpEnableAgain;         // Gain at which frame rate reduction starts, U.6 (effective when aRouteEn = 0; set refresh when updating) | [0x40-0xffff]
    FH_UINT8 u08InttPrec;                   // Exposure precision, in lines | [0x0-0xff]
    FH_UINT8 u08InttOffset;                 // Exposure time offset to configure when sensor intt and again have an offset relationship, in microseconds | [0x0-0xff]
} AE_DEFAULT_CFG;

typedef struct _AE_ROUTE_CFG_S_ {
    FH_UINT16 u16Piris[16];   // Aperture for each node; set refresh when updating | [0x0-0xfff]
    FH_UINT32 u32Intt[16];    // Exposure time for each node, unit set by inttUnitSel; set refresh when updating | [0x0-0xfffff]
    FH_UINT16 u16AGain[16];   // Analog gain for each node, U.6; set refresh when updating | [0x40-0xffff]
    FH_UINT16 u16DGain[16];   // Digital gain for each node, U.6; set refresh when updating | [0x40-0x3ff]
    FH_UINT8 u08LumaRef[16];  // Reference brightness for each node; set refresh when updating | [0x0-0xff]
} AE_ROUTE_CFG;

typedef struct _ISP_AE_INFO_S_
{
    FH_UINT32   u32Intt;          // Sensor exposure in lines | [0~0xffffffff]
    FH_UINT32   u32IspGain;       // ISP gain, U4.8, 0x100 = 1x | [0~0xfff]
    FH_UINT32   u32SensorGain;    // Sensor gain, U.6, 0x40 = 1x |[0~0xffffffff]
    FH_UINT32   u32TotalGain;     // Total gain, U.6, 0x40 = 1x | [0~0xffffffff]
} ISP_AE_INFO;

typedef struct _ISP_AE_INFO_2_S_
{
    FH_UINT32   u32Intt;          // Sensor exposure in lines | [0~0xffffffff]
    FH_UINT32   u32PreGain;       // ISP pre-gain, U4.8, 0x100 = 1x | [0~0xfff]
    FH_UINT32   u32PostGain;      // ISP post-gain, U4.8, 0x100 = 1x | [0~0xfff]
    FH_UINT32   u32SensorGain;    // Sensor gain, U.6, 0x40 = 1x |[0~0xffffffff]
    FH_UINT32   u32TotalGain;     // Total gain, U.6, 0x40 = 1x | [0~0xffffffff]
} ISP_AE_INFO_2;

typedef struct _ISP_AE_STATUS_S_
{
    FH_UINT8 u08TarLuma;           // Target brightness | [0x0-0xff]
    FH_UINT8 u08CurrLuma;          // Current brightness | [0x0-0xff]
    FH_UINT16 u16ErrorLuma;        // Difference between current frame brightness and target, S.4, tar-curr | [0x0-0x1fff]
    FH_UINT32 u32CurrIntt;         // Current exposure time, in microseconds | [0x0-0xfffff]
    FH_UINT16 u16CurrPiris;        // Current aperture | [0x0-0xfff]
    FH_UINT16 u16CurrDgain;        // Current ISP gain, U.6 | [0x0-0xffff]
    FH_UINT16 u16CurrAgain;        // Current sensor gain, U.6 | [0x0-0xffff]
    FH_UINT32 u32CurrTotalGain;    // Current total gain, U.6 | [0x0-0xffffffff]
    FH_UINT16 u16CurrInttLine;     // Current exposure time, in lines | [0x0-0xffff]
    FH_UINT16 u16CurrFrameHeight;  // Current frame height | [0x0-0xffff]
    FH_UINT16 u16Ev;               // Current ambient light intensity | [0x0-0xffff]
    FH_UINT8 u08CurrNodeId;        // Current node ID (only valid when aRouteEn = 1) | [0x0-0xf]
    FH_BOOL bOpStatus;             // Current AE status: 0 = stopped, 1 = running | [0x0-0x1]
    FH_UINT32 u32ExpParam;         // Current total exposure parameter; exposure time in lines, gains at .6 precision | [0x0-0xffffffff]
    FH_UINT16 u16Piris[16];        // Aperture for the node | [0x0-0xfff]
    FH_UINT32 u32Intt[16];         // Exposure time for the node, unit set by inttUnitSel | [0x0-0xfffff]
    FH_UINT16 u16DGain[16];        // Digital gain for the node, U.6 | [0x0-0xffff]
    FH_UINT16 u16AGain[16];        // Analog gain for the node, U.6 | [0x0-0xffff]
    FH_UINT16 u16ActInttMax;       // Maximum intt applied by the strategy, in lines | [0x0-0xffff]
    FH_UINT16 u16ActAgainMax;      // Maximum again applied by the strategy, U.6 | [0x0-0xffff]
    FH_UINT16 u16ActDgainMax;      // Maximum dgain applied by the strategy, U.6 | [0x0-0xffff]
    FH_UINT16 u16SensorInttMax;    // Sensor-supported maximum intt in lines, from the sensor library | [0x0-0xffff]
    FH_UINT16 u16SensorInttMin;    // Sensor-supported minimum intt in lines, from the sensor library | [0x0-0xffff]
    FH_UINT16 u16SensorAgainMax;   // Sensor-supported maximum again, U.6, from the sensor library | [0x0-0xffff]
    FH_UINT16 u16SensorAgainMin;   // Sensor-supported minimum again, U.6, from the sensor library | [0x0-0xffff]
    FH_UINT16 u16DgainMax;         // ISP-supported maximum dgain, U.6, determined by hardware bit width | [0x0-0xffff]
    FH_UINT16 u16DgainMin;         // ISP-supported minimum dgain, U.6, determined by hardware bit width | [0x0-0xffff]
} ISP_AE_STATUS;

typedef struct _AE_USER_STATUS_S_
{
    FH_UINT8 u08TarLuma;         // Current target brightness | [0x0-0xff]
    FH_UINT32 u32CurrTotalGain;  // Current total gain, U.6 | [0x0-0xffffffff]
    FH_BOOL bOpStatus;           // Current AE status: 0 = stopped, 1 = running | [0x0-0x1]
    FH_UINT32 u32CurrIntt;       // Current exposure time, in microseconds | [0x0-0xfffff]
    FH_UINT16 u16CurrInttLine;   // Current exposure time, in lines | [0x0-0xffff]
    FH_UINT16 u16ActInttMax;     // Maximum intt applied by the strategy, in lines; no greater than u16SensorInttMax without slow shutter | [0x0-0xffff]
    FH_UINT16 u16SensorInttMax;  // Sensor-supported maximum intt in lines, excluding slow shutter; maximum exposure within one frame | [0x0-0xffff]
} AE_USER_STATUS;

/**|AWB|**/
typedef struct _AWB_ENABLE_CFG_S_
{
    FH_BOOL bAwbEn;          // AWB master enable | [0x0-0x1]
    FH_BOOL bMwbEn;          // Manual WB: 1 = configure R, G and B gains manually, 0 = adjust in real time from statistics | [0x0-0x1]
    FH_BOOL bPureColorEn;    // Enable solid-color object detection | [0x0-0x1]
    FH_BOOL bCompEn;         // Enable gain compensation | [0x0-0x1]
    FH_BOOL bInOutEn;        // Enable indoor/outdoor scene detection | [0x0-0x1]
    FH_BOOL bLightWeightEn;  // Enable brightness-dependent weighting | [0x0-0x1]
    FH_BOOL bMultiCTEn;      // Enable mixed color temperatures | [0x0-0x1]
    FH_BOOL bAddWPEn;        // Enable additional color-temperature points | [0x0-0x1]
    FH_BOOL bMinMaxSel;      // Gain calculation: 0 = use minimum, 1 = use maximum | [0x0-0x1]
    FH_BOOL bMinNormEn;      // Enable brightness normalization when gain calculation uses the minimum | [0x0-0x1]
    FH_UINT8 u08AwbAlgType;  // 0: Gray World, 1: Global Alg, 2: Advanced Alg | [0x0-0x2]
    FH_BOOL bRefresh;        // Refresh AWB control parameters and initialize AWB: 0 = no refresh, 1 = refresh | [0x0-0x01]
} AWB_ENABLE_CFG;

typedef struct _AWB_WHITE_POINT_S_
{
    FH_UINT16 u16BOverG;  // B/G component of the calibrated white point | [0-0xffff]
    FH_UINT16 u16ROverG;  // R/G component of the calibrated white point | [0-0xffff]
} AWB_WHITE_POINT;

typedef struct _STAT_WHITE_POINT_S_
{
    FH_UINT16 u16Coordinate_w;  // AWB white-box horizontal coordinate, U3.7 | [0-0x3ff]
    FH_UINT16 u16Coordinate_h;  // AWB white-box vertical coordinate, U3.7 | [0-0x3ff]
} STAT_WHITE_POINT;

typedef struct _AWB_CT_CFG_S_
{
    FH_UINT8 u08ColorTempNum;         // Number of color-temperature boxes, range 4~12 | [0x4-0xc]
    FH_UINT8 u08CtWidthThl;           // Lower width threshold for each color-temperature box, U.7; width is perpendicular to the calibrated color-temperature line. Larger values increase white-point likelihood. ctWidth uses ctWidthThl below config21 ctWidthGainThl | [0x0-0xff]
    FH_UINT8 u08CtWidthThh;           // Upper width threshold for each color-temperature box, U.7; width is perpendicular to the calibrated color-temperature line. Larger values increase white-point likelihood. ctWidth uses ctWidthThh above config21 ctWidthGainThh and is linearly interpolated between thresholds | [0x0-0xff]
    FH_UINT16 u16CtWidthGainThh;      // Upper gain threshold for color-temperature box width (U12.4) | [0x0-0xffff]
    FH_UINT16 u16CtWidthGainThl;      // Lower gain threshold for color-temperature box width (U12.4) | [0x0-0xffff]
    AWB_WHITE_POINT stWhitePoint[4];  // Calibrated white-point structures | [AWB_WHITE_POINT]
    STAT_WHITE_POINT stPoint[6];      // AWB white-box points A, B, C, D, E, F: Ax=Bx By=Cy Dy=Ey Ex=Fx | [STAT_WHITE_POINT]
} AWB_CT_CFG;

typedef struct _AWB_LIGHT_CFG_S_
{
    FH_BOOL bLightWeightThMode;    // 0 = built-in threshold table, 1 = user-defined thresholds | [0x0-0x1]
    FH_UINT8 u08LightWeightTh[6];  // Brightness thresholds, monotonically increasing | [0x0-0xff]
    FH_UINT8 u08LightWeight[6];    // Brightness weights for the corresponding thresholds | [0x0-0xff]
} AWB_LIGHT_CFG;

typedef struct _AWB_SCENE_CFG_S_
{
    FH_UINT8 u08SingleCTRatioThl;   // Lower single-color-temperature ratio threshold: when previously single, a lower ratio indicates mixed color temperatures, in percent 0~100% | [0x0-0x64]
    FH_UINT8 u08SingleCTRatioThh;   // Upper single-color-temperature ratio threshold: when previously mixed, a higher ratio indicates a single color temperature, in percent 0~100% | [0x0-0x64]
    FH_UINT8 u08MultiSatScaler;     // Saturation scaling for mixed color temperatures, gain = multiSatScaler/0xff; smaller values reduce saturation (not currently supported) | [0x0-0xff]
    FH_UINT8 u08MultiCTWeight[12];  // Weight of each color-temperature point for mixed color temperatures | [0x0-0xff]
    FH_UINT8 u08LumaDiffRatioTh;    // Solid-color luma difference ratio threshold; difference divided by average below this value satisfies the luma criterion | [0x0-0x64]
    FH_UINT8 u08ChromaDiffRatioTh;  // Solid-color chroma difference ratio threshold; difference divided by average below this value satisfies the chroma criterion | [0x0-0x64]
    FH_BOOL bInOutType;             // Indoor/outdoor detection: 0 = automatic, 1 = manual | [0x0-0x1]
    FH_BOOL bManualType;            // Indoor/outdoor type in manual mode: 0 = indoor, 1 = outdoor | [0x0-0x1]
    FH_UINT16 u16InDoorThresh;      // Indoor detection exposure threshold in us; above this exposure time the indoor probability is 100% | [0x0-0xffff]
    FH_UINT16 u16OutDoorThresh;     // Outdoor detection exposure threshold in us; at or below this exposure time the outdoor probability is 100% | [0x0-0xffff]
    FH_UINT8 u08OutWeight[12];      // Outdoor weights for each color-temperature point | [0x0-0xff]
} AWB_SCENE_CFG;

typedef struct _AWB_ADD_WHITE_AREA_S_
{
    FH_BOOL bAddWPEn;     // Enable additional white point | [0x0-0x1]
    FH_UINT8 u08ByWidth;  // B-Y width of the additional white point's color-temperature box, U.7 | [0x0-0xff]
    FH_UINT8 u08RyWidth;  // R-Y width of the additional white point's color-temperature box, U.7 | [0x0-0xff]
} AWB_ADD_WHITE_AREA;

typedef struct _AWB_ADD_CT_CFG_S_
{
    AWB_ADD_WHITE_AREA stAddWhiteArea[4];  // Additional white-point enable and color-temperature box configuration | [AWB_ADD_WHITE_AREA]
    AWB_WHITE_POINT stAddWhitePoint[4];    // Calibrated additional white-point structures | [AWB_WHITE_POINT]
} AWB_ADD_CT_CFG;

typedef struct _ISP_AWB_GAIN_S_ {
    FH_UINT16 u16Rgain;  // Manual R channel gain, U.9 | [0x0-0x1fff]
    FH_UINT16 u16Ggain;  // Manual G channel gain, U.9 | [0x0-0x1fff]
    FH_UINT16 u16Bgain;  // Manual B channel gain, U.9 | [0x0-0x1fff]
} ISP_AWB_GAIN;

typedef struct _AWB_MANUAL_CFG_S_
{
    ISP_AWB_GAIN stAwbGain;  // Manual WB gain values | [ISP_AWB_GAIN]
} AWB_MANUAL_CFG;

typedef struct _AWB_COMP_CFG_S_
{
    FH_UINT8 u08REnhance;  // R channel gain compensation, U.6 | [0x0-0xff]
    FH_UINT8 u08BEnhance;  // B channel gain compensation, U.6 | [0x0-0xff]
    FH_UINT8 u08GEnhance;  // G channel gain compensation, U.6 | [0x0-0xff]
} AWB_COMP_CFG;

typedef struct _AWB_DEFAULT_CFG_S_
{
    AWB_ENABLE_CFG stAwbEnableCfg;  // AWB enable configuration | [AWB_ENABLE_CFG]
    FH_UINT16 u16Speed;             // Larger values increase adjustment speed | [0x0-0xfff]
    FH_UINT8 u08StatThh;            // Upper brightness threshold for statistics pixels, normalized to 255 | [0x0-0xff]
    FH_UINT8 u08StatThl;            // Lower brightness threshold for statistics pixels, normalized to 255 | [0x0-0xff]
    AWB_CT_CFG stAwbCtCfg;          // AWB color-temperature configuration | [AWB_CT_CFG]
    AWB_LIGHT_CFG stAwbLightCfg;    // AWB brightness threshold and weight configuration | [AWB_LIGHT_CFG]
    AWB_SCENE_CFG stAwbSceneCfg;    // AWB scene detection configuration | [AWB_SCENE_CFG]
    AWB_ADD_CT_CFG stAwbAddCtCfg;   // AWB additional color-temperature configuration | [AWB_ADD_CT_CFG]
    AWB_MANUAL_CFG stAwbManualCfg;  // AWB manual gain configuration | [AWB_MANUAL_CFG]
    AWB_COMP_CFG stAwbCompCfg;      // AWB gain compensation configuration | [AWB_COMP_CFG]
} AWB_DEFAULT_CFG;

typedef struct _ISP_AWB_STATUS_S_
{
    FH_UINT16 u16RGain;            // Red gain (U4.6) | [0x0-0x3ff]
    FH_UINT16 u16GGain;            // Green gain (U4.6) | [0x0-0x3ff]
    FH_UINT16 u16BGain;            // Blue gain (U4.6) | [0x0-0x3ff]
    FH_UINT16 u16CurrBOverG;       // Current B/G (horizontal coordinate, U4.12) | [0x0-0xffff]
    FH_UINT16 u16CurrROverG;       // Current R/G (vertical coordinate, U4.12) | [0x0-0xffff]
    FH_UINT16 u16RAvg;             // Current statistical red average (U10) | [0x0-0x3ff]
    FH_UINT16 u16GAvg;             // Current statistical green average (U10) | [0x0-0x3ff]
    FH_UINT16 u16BAvg;             // Current statistical blue average (U10) | [0x0-0x3ff]
    FH_UINT8 u08Pos;               // Current color-temperature position: 0 = closest to left statistics point, 255 = closest to right | [0x0-0xff]
    FH_UINT8 u08CurrLeft;          // Index of the statistics point to the left of the current color temperature | [0x0-0xf]
    FH_UINT8 u08CurrRight;         // Index of the statistics point to the right of the current color temperature | [0x0-0xf]
    FH_UINT8 u08UnknownProb;       // Current probability of an uncertain scene, in percent | [0x0-0x64]
    FH_UINT8 u08PureColorProb;     // Current probability of a solid-color scene, in percent | [0x0-0x64]
    FH_UINT8 u08OutdoorProb;       // Current probability of an outdoor scene, in percent | [0x0-0x64]
    FH_UINT8 u08IndoorSingleProb;  // Current probability of an indoor single-color-temperature scene, in percent | [0x0-0x64]
    FH_UINT8 u08IndoorMultiProb;   // Current probability of an indoor mixed-color-temperature scene, in percent | [0x0-0x64]
    FH_UINT8 u08CtNum[12];         // Number of blocks for each color temperature | [0x0-0xff]
    FH_UINT8 u08CtAddNum[4];       // Number of blocks for additional white points | [0x0-0xff]
} ISP_AWB_STATUS;

/**|CCM|**/
typedef struct _CCM_TABLE_S_
{
    FH_SINT16 s16CcmTable[4][12];  // CCM matrix table | [-4096~0xfff]
} CCM_TABLE;

typedef struct _ISP_CCM_CFG_S_ {
    FH_SINT16 s16CcmTable[12];  // CCM matrix table | [-4096~0xfff]
} ISP_CCM_CFG;

/**|GAMMA|**/
typedef enum IPB_GAMMA_MODE_S_ {
    GAMMA_OFF       = 0, // Disable gamma
    GAMMA_MODE_YC   = 1, // Gamma YC mode
    GAMMA_MODE_RGB  = 2, // Gamma RGB mode
    GAMMA_MODE_RGBY = 3, // Gamma RGBY mode
    IPB_GAMMA_MODE_DUMMY =0xffffffff,
} IPB_GAMMA_MODE;

typedef enum _GAMMA_BUILTIN_IDX_ {
    GAMMA_CURVE_10 = 0, // Gamma curve 1.0
    GAMMA_CURVE_12 = 1, // Gamma curve 1.2
    GAMMA_CURVE_14 = 2, // Gamma curve 1.4
    GAMMA_CURVE_16 = 3, // Gamma curve 1.6
    GAMMA_CURVE_18 = 4, // Gamma curve 1.8
    GAMMA_CURVE_20 = 5, // Gamma curve 2.0
    GAMMA_CURVE_22 = 6, // Gamma curve 2.2
    GAMMA_CURVE_24 = 7, // Gamma curve 2.4
    GAMMA_CURVE_26 = 8, // Gamma curve 2.6
    GAMMA_CURVE_28 = 9, // Gamma curve 2.8
    GAMMA_BUILTIN_IDX_DUMMY =0xffffffff,
} GAMMA_BUILTIN_IDX;

typedef struct _ISP_GAMMA_CFG_S_
{
    FH_BOOL        bGammaEn;    // Gamma control enable | [0~1]
    IPB_GAMMA_MODE u8GammaMode; // Gamma module input: 0: gamma off, 1: YC mode, 2: RGB mode, 3: RGBY mode |[0-0x3]
    CURVE_TYPE        eCCurveType;       // C gamma control mode: 0 = built-in gamma table, 1 = user-defined gamma table | [0~1]
    GAMMA_BUILTIN_IDX eCGammaBuiltInIdx; // Built-in C gamma table index, effective when C gamma control mode = 0 | [0~0xf]
    FH_UINT16         u16CGamma[160];    // User-defined C gamma table | [0~0x3ff]
    CURVE_TYPE        eYCurveType;       // Y gamma control mode: 0 = built-in gamma table, 1 = user-defined gamma table | [0~1]
    GAMMA_BUILTIN_IDX eYGammaBuiltInIdx; // Built-in Y gamma table index, effective when Y gamma control mode = 0 | [0~0xf]
    FH_UINT16         u16YGamma[160];    // User-defined Y gamma table | [0~0x3ff]
} ISP_GAMMA_CFG;
/**|BLC|**/
typedef struct _ISP_BLC_ATTR_S_
{
    FH_BOOL   bGainmappingEn; // 0: manual, 1: gain mapping mode | [0-0x1]
    FH_BOOL   bBlcDeltaModeEn;// Per-channel BLC delta mode: 0 = off, 1 = on | [0-0x1]
    FH_UINT16 u16Blclv;       // Manual black level | [0-0xffff]
    FH_UINT16 u16ChannelMode; // 0: set BLC for all channels, 1: set BLC per channel | [0-0x1]
    FH_UINT16 u16BlcChannel0; // Channel 0 BLC value | [0-0xffff]
    FH_UINT16 u16BlcChannel1; // Channel 1 BLC value | [0-0xffff]
    FH_UINT16 u16BlcChannel2; // Channel 2 BLC value | [0-0xffff]
    FH_UINT16 u16BlcChannel3; // Channel 3 BLC value | [0-0xffff]
    FH_UINT16 u16Blc[GAIN_NODES];// BLC values at different gains | [0-0xffff]
    FH_SINT8  s08BlcDeltaValR;// Manual BLC R delta | [-128~127]
    FH_SINT8  s08BlcDeltaValG;// Manual BLC G delta | [-128~127]
    FH_SINT8  s08BlcDeltaValB;// Manual BLC B delta | [-128~127]
    FH_SINT8  s08BlcDeltaR[GAIN_NODES];// BLC R delta at different gains | [-128~127]
    FH_SINT8  s08BlcDeltaG[GAIN_NODES];// BLC G delta at different gains | [-128~127]
    FH_SINT8  s08BlcDeltaB[GAIN_NODES];// BLC B delta at different gains | [-128~127]
} ISP_BLC_ATTR;
/**|GB|**/
typedef struct _ISP_GB_CFG_S_
{
    FH_BOOL   bGBEn;        // Green balance control enable | [0~1]
    FH_BOOL   bGBNewModeEn; // New green balance mode: 0 = off, 1 = on | [0~1]
    FH_UINT16 u16Th;        // Upper threshold | [0-0xffff]
    FH_UINT16 u16Tl;        // Lower threshold | [0-0xffff]
    FH_SINT16 s16GrRatio;   // Gr channel ratio | [-512~511]
    FH_SINT16 s16GbRatio;   // Gb channel ratio | [-512~511]
} ISP_GB_CFG;
/**|DPC|**/
typedef struct _DYNAMIC_DPC_CFG_S_
{
    FH_BOOL  bDpcEn;  // Defective-pixel correction enable | [0~1]
    FH_BOOL  bGainMappingEn; // 0: manual, 1: gain mapping | [0~1]
    FH_UINT8 ctrl_mode;      // Defective-pixel correction mode: 0~3, larger values are stronger | [0~3]
    FH_UINT8 u08Str;         // Defective-pixel correction strength, U1.3 | [0-0xf]
    FH_UINT8 u08DpcMode; // 0: off, 1: white-pixel correction, 2: black-pixel correction, 3: both | [0~3]
    FH_UINT8 u08Strenght[GAIN_NODES]; // DPC strength at different gains | [0-0xf]
    FH_UINT8 u08WhiteThr[GAIN_NODES]; // White-pixel DC threshold at different gains | [0-0xff]
    FH_UINT8 u08BlackThr[GAIN_NODES]; // Black-pixel threshold at different gains | [0-0xff]
    FH_UINT8 u08wdc;                  // Manual white-pixel threshold | [0-0xff]
    FH_UINT8 u08bdc;                  // Manual black-pixel threshold | [0-0xff]
} DYNAMIC_DPC_CFG;
/**|LSC|**/
typedef struct _ISP_LSC_CFG_S_
{
    FH_BOOL   bLscEn;       // Lens shading correction enable | [0~1]
    FH_UINT32 u32Coff[299]; // Compensation coefficients | [0~0xffffffff]
} ISP_LSC_CFG;
/**|NR3D|**/
typedef struct _ISP_NR3D_CFG_S_
{
    FH_BOOL   bNR3DEn;                       // 3D noise reduction enable | [0~1]
    FH_BOOL   bGainMappingEn;                // 0: manual, 1: gain mapping | [0~1]
    FH_BOOL   bPresetMap;                    // 0: built-in coeff map (selected by coeff_map_idx), 1: custom coeff map | [0-0x1]
    FH_BOOL   bMtParam1Mode;                 // 0: built-in mtparam1 map (selected by mt_param1), 1: custom mt_param1 map | [0-0x1]
    FH_UINT8  u08CoeffMapIdx;                // Coeff mapping curve (0 or 1 recommended for daytime): 0~7 gives progressively smoother transitions but weaker strength | [0-0x7]
    FH_UINT8  u08GlutIdx;                    // Sensor pre-correction curve index | [0-0xf]
    FH_UINT8  u08RefCoeffRatio;              // Reference frame coeff scaling factor; smaller values converge faster but can cause ghosting if too small | [0x0-0xf]
    FH_BOOL   bCoeffParam;                   // Coeff control parameter: 0 = small effect range, 1 = large effect range | [0x0-0x1]
    FH_BOOL   bCoeffMode;                    // Coef processing mode | [0-1]
    FH_UINT8  u08Dc;                         // DC value, U8 | [0-0xff]
    FH_UINT8  u08CoeffOffset;                // Coeff offset, U8 | [0-0xff]
    FH_UINT8  u08MtParam0;                   // NR3D filter parameter 0: smaller values remove more low-frequency noise but cause more motion ghosting; larger values reduce both effects | [0x0-0xff]
    FH_UINT8  u08MtParam1;                   // NR3D filter parameter 1, strength 0~4: smaller values give weaker denoising and more residual noise; larger values give stronger denoising and more residual noise. Recommended: 0 or 1 in bright conditions, 2, 3 or 4 in low light | [0x0-0x7]
    FH_UINT8  u08MtStr;                      // Motion estimation level, U8 | [0-0xff]
    FH_UINT8  u08Nr3dCoeffOffsetMap[GAIN_NODES]; // Coeff offset level, U8 | [0~0xff]
    FH_UINT8  u08CoefIdxMap[GAIN_NODES];     // Coef index selection at different gains | [0-0xf]
    FH_UINT8  u08MtStrMap[GAIN_NODES];       // NR3D motion estimation level | [0~0xff]
    FH_UINT8  u08MtParam0StrMap[GAIN_NODES];  // NR3D motion estimation param0 level | [0~0xff]
    FH_UINT8  u08MtParam1StrMap[GAIN_NODES];  // NR3D motion estimation param1 level | [0~0x7]
    FH_UINT8  u08MtParam1GUserX0Map[GAIN_NODES];  // NR3D custom mt_param1 G channel X0 point | [0~0x3f]
    FH_UINT8  u08MtParam1GUserY0Map[GAIN_NODES];  // NR3D custom mt_param1 G channel Y0 point | [0~0x3f]
    FH_UINT8  u08MtParam1GUserX1Map[GAIN_NODES];  // NR3D custom mt_param1 G channel X1 point | [0~0x3f]
    FH_UINT8  u08MtParam1GUserY1Map[GAIN_NODES];  // NR3D custom mt_param1 G channel Y1 point | [0~0x3f]
    FH_UINT8  u08MtParam1UserRRatioMap[GAIN_NODES];  // NR3D custom mt_param1 R-to-G channel ratio | [0~0xff]
    FH_UINT8  u08MtParam1UserBRatioMap[GAIN_NODES];  // NR3D custom mt_param1 B-to-G channel ratio | [0~0xff]
} ISP_NR3D_CFG;

typedef struct _ISP_NR3D_COEFF_CFG_
{
    FH_UINT8 u08CoeffX0; // First NR3D coeff mapping curve point, X coordinate. X0<X1<X2<X3 | [1~0xff]
    FH_UINT8 u08CoeffX1; // Second NR3D coeff mapping curve point, X coordinate | [1~0xff]
    FH_UINT8 u08CoeffX2; // Third NR3D coeff mapping curve point, X coordinate | [1~0xff]
    FH_UINT8 u08CoeffX3; // Fourth NR3D coeff mapping curve point, X coordinate | [1~0xff]
    FH_UINT16 u16CoeffY0; // First NR3D coeff mapping curve point, Y coordinate. Y0<=Y1<=Y2<=Y3 | [0~0xffff]
    FH_UINT16 u16CoeffY1; // Second NR3D coeff mapping curve point, Y coordinate | [0~0xffff]
    FH_UINT16 u16CoeffY2; // Third NR3D coeff mapping curve point, Y coordinate | [0~0xffff]
    FH_UINT16 u16CoeffY3; // Fourth NR3D coeff mapping curve point, Y coordinate | [0~0xffff]
} ISP_NR3D_COEFF_CFG;

/**|LTM|**/
typedef struct _ISP_LTM_CFG_S_
{
    FH_BOOL    bLtmEn;               // Linear gain mode: 0 = manual, 1 = gainMapping | [0~1]
    CURVE_TYPE eCurveType;           // Preset curve type | [1~2]
    FH_UINT32  u32TonemapCurve[128]; // LTM curve table | [1~0xffffffff]
    FH_UINT32  u32LtmIdx;            // In normal mode: 0~14 = internal table coefficients, 15 = user-defined | [0-0xf]
    FH_BOOL bMode;                   // 0 = wide dynamic range mode, 1 = non-WDR mode | [0~1]
    FH_BOOL  bLtmHwEn;               // LTM hardware module switch | [0-0x1]
    FH_BOOL  bYPreScalerEn;          // Enable normal and highlight brightness scale settings in bright light | [0-0x1]
    FH_UINT8 u08HlYScaler;           // Highlight brightness scale, larger values are brighter, U.5 | [0-0x3f]
    FH_UINT8 u08NlYScaler;           // Normal brightness scale, larger values are brighter, U.5 | [0-0x3f]
    FH_UINT8 u08YMaxRatio;           // Compensation factor for the measured maximum pixel value, U.6 | [0-0xff]
    FH_UINT8 u08YMeanRatio;          // Compensation factor for the measured mean pixel value, U.6 | [0-0xff]
    FH_UINT8 u08YMinRatio;           // Compensation factor for the measured minimum pixel value, U.6 | [0-0xff]
    FH_UINT8 u08NlCtr;   // Local contrast at normal brightness; larger values increase contrast and noise | [0-0xff]
    FH_UINT8 u08Weight1; // Old/new LTM blending at normal brightness; smaller values use more new LTM | [0-0xff]
    FH_UINT8 u08Weight3; // Old/new LTM blending in highlights; smaller values use more new LTM | [0-0xff]
    FH_UINT8 u08Weight0; // Old/new LTM blending in low light; smaller values use more new LTM | [0-0xff]
    FH_UINT8 u08Weight2; // Old/new LTM blending in brighter areas; smaller values use more new LTM | [0-0xff]
    FH_UINT8 u08NlYScalerMap[GAIN_NODES]; // Normal brightness scale | [0-0xff]
    FH_UINT8 u08HlYScalerMap[GAIN_NODES]; // Highlight scale | [0-0xff]
    FH_UINT8 u08NlCtrMap[GAIN_NODES];     // Local contrast | [0-0xff]
    FH_UINT8 u08LtmWinIdxMap[GAIN_NODES]; // Window index selection | [0-0xf]
    FH_UINT8 u08EpsWdr;                   // Filter parameter for WDR scenes | [0-0xf]
    FH_UINT8 u08EpsLinear;                // Filter parameter for normal scenes | [0-0xf]
    FH_UINT8 u08NlYPreScaler[4];             // Normal brightness scale at 1/16, 1/8, 1/4 and 1/2 inttMax; larger values are brighter, U.5 | [0-0x3f]
    FH_UINT8 u08HlYPreScaler[4];             // Highlight brightness scale at 1/16, 1/8, 1/4 and 1/2 inttMax; larger values are brighter, U.5 | [0-0x3f]
} ISP_LTM_CFG;
/**|NR2D|**/
typedef struct _ISP_NR2D_CFG_S_
{
    FH_BOOL   bNR2DEn;        // 2D noise reduction enable | [0~1]
    FH_BOOL   bGainMappingEn; // 0: manual, 1: gain mapping | [0~1]
    FH_UINT8  u8BlendingVal;  // NR2D blending ratio | [0-0xff]
    FH_UINT8  u8Nr2dSft;      // NR2D noise estimation shift factor, U4 | [0-0xf]
    FH_UINT8  u8CoeffOffset;  // NR2D coeff offset | [0-0xf]
    FH_UINT8  u08Str;         // NR2D noise reduction strength, U4.4 | [0-0xff]
    FH_UINT16 u16K1;          // Slope of slope K, U2.6 | [0-0xff]
    FH_UINT16 u16K2;          // Offset of slope K, U8 | [0-0xff]
	FH_UINT16 u16O1;          // Slope of offset O, U8 | [0-0x1ff]
	FH_UINT16 u16O2;          // Offset of offset O, U8 | [0-0x1ff]
    FH_UINT8  u08StrMap[GAIN_NODES]; // NR2D level | [0~0xff]
} ISP_NR2D_CFG;

/**|HLR|**/
typedef struct _ISP_HLR_CFG_S_
{
    FH_BOOL  bHlrEn;   // Highlight recovery enable | [0-1]
    FH_SINT8 s08Level; // HLR compensation factor S1.7, hlr_val = hlr_val*(128+comp_level)>>7 |  [-128-127]
} ISP_HLR_CFG;
/**|IE|**/
typedef struct _ISP_CONTRAST_CFG_S_
{
    FH_BOOL  bYcEn;                 // Brightness control enable | [0~1]
    FH_BOOL  bGainMappingEn;        // 0: manual, 1: gain mapping | [0-1]
    FH_UINT8 u08Crt;                // Contrast in manual mode, U2.6 | [0-0xff]
    FH_UINT8 u08Mid;                // Center brightness for contrast correction in manual mode; not currently supported | [0-0xff]
    FH_UINT8 u08CrtMap[GAIN_NODES]; // Contrast at different noise levels, U2.6 | [0~0xff]
} ISP_CONTRAST_CFG;
typedef struct _ISP_BRIGHTNESS_CFG_S_
{
    FH_BOOL  bYcEn;          // Brightness control enable | [0~1]
    FH_BOOL  bGainMappingEn; // 0: manual, 1: gain mapping | [0~1]
    FH_SINT8 s08Brt;         // Brightness in manual mode, S8 (-128 to 127) | [-128~127]
    FH_SINT8 s08BrtMap[GAIN_NODES]; // Brightness at different noise levels, S8 | [-128~127]
} ISP_BRIGHTNESS_CFG;
/**|CE|**/
typedef struct _ISP_SAT_CFG_S_
{
    FH_BOOL  bGainMappingEn;        // 0: manual, 1: gain mapping | [0~1]
    FH_SINT8 s08RollAngle;          // Chroma rotation factor | [-64,63]
    FH_UINT8 u08Sat;                // Saturation adjustment factor, U3.5 | [0-0xff]
    FH_UINT8 u08BlueSup;           // Blue saturation component, U2.6 | [0-0xff]
    FH_UINT8 u08RedSup;            // Red saturation component, U2.6 | [0-0xff]
    FH_BOOL bPresetLut;            // Luma gain suppression LUT: 0 = built-in map, 1 = custom map |[0~1]
    FH_BOOL bGlutEn;               // Luma gain suppression: 0 = off, 1 = on |[0~1]
    FH_UINT8 u08ThhSup;            // Suppression threshold: smaller values give stronger suppression |[0~0xff]
    FH_BOOL bThhMode;              // Suppression threshold control: 0 = manual, 1 = mapping |[0~1]
    FH_BOOL bThreshEn;             // Threshold suppression: 0 = off, 1 = on |[0~1]
    FH_UINT8 u08SatParaR1;         // White threshold: saturation below this value is set to 0 | [0-0xff]
    FH_UINT8 u08CeGainWeight;      // Luma gain suppression LUT blending weight | [0-0xff]
    FH_UINT8 u08Gain[32][4];       // Luma gain suppression map: 128 entries | [0-0xf]
    FH_UINT8 u08SatMap[GAIN_NODES]; // Brightness at different noise levels, U3.5 | [0~0xff]
    FH_UINT8 u08ThhMap[GAIN_NODES]; // Suppression threshold at different noise levels |[0~0xff]
    FH_UINT8 u08GainWeightMap[GAIN_NODES]; // Luma gain suppression LUT blending weight at different noise levels |[0~0xff]
} ISP_SAT_CFG;
/**|APC|**/
typedef struct _ISP_APC_CFG_S_
{
    FH_BOOL bApcEn;    // Sharpness control enable | [0-0x1]
    FH_BOOL bPreWeightEn;// Enable detail and edge weights in bright light | [0x0-0x1]
    FH_BOOL bLightStrEn;// Enable brightness-dependent sharpening strength | [0x0-0x1]
    FH_BOOL bLutMode;  // LUT coefficient selection: 0 = coefficient table, 1 = manual coefficients | [0~1]
    FH_UINT8  u08DetailLutNum;  // Detail enhancement LUT coefficient selection | [0-0x7]
    FH_UINT8  u08EdgeLutNum;    // Edge sharpening LUT coefficient selection | [0-0x7]
    FH_BOOL   bFilterMode;      // Filter selection: 0 = coefficient table, 1 = manual coefficients | [0~1]
    FH_BOOL   bLightDeStrEn;    // Enable brightness-dependent detail sharpening strength | [0x0-0x1]
    FH_BOOL   bLightEdgeStrEn;  // Enable brightness-dependent edge sharpening strength | [0x0-0x1]
    FH_UINT8  u08DetailFNum;    // Detail filter selection | [0-0x3]
    FH_UINT8  u08EdgeFNum;      // Edge filter selection | [0-0x3]
    FH_BOOL   bGainMappingEn;   // 0: manual, 1: gain mapping | [0~1]
    FH_UINT8  u08Pgain;         // Overall APC positive gain | [0-0xff]
    FH_UINT8  u08Ngain;         // Overall APC negative gain | [0-0xff]
    FH_UINT8  u08NoiseTh;       // Noise threshold; larger values reduce noise sharpening, but excessive values affect detail and edges |[0-0xff]
    FH_UINT8  u08DetailWeight;  // Detail sharpening blending weight, U4 | [0x0-0xf]
    FH_UINT8  u08EdgeWeight;    // Edge sharpening blending weight, U4 | [0x0-0xf]
    FH_UINT8  u08NoiseWeight;   // Noise reduction blending weight, U4 | [0x0-0xf]
    FH_UINT8  u08Overshoot;     // White edge suppression; smaller values suppress more strongly | [0x0-0xff]
    FH_UINT8  u08Undershoot;    // Black edge suppression; smaller values suppress more strongly | [0x0-0xff]
    FH_UINT8 u08DetailPreWeight0;// Detail pre_weight0 at 1/16 inttMax | [0x0-0xf]
    FH_UINT8 u08DetailPreWeight1;// Detail pre_weight1 at 1/8 inttMax | [0x0-0xf]
    FH_UINT8 u08DetailPreWeight2;// Detail pre_weight2 at 1/4 inttMax | [0x0-0xf]
    FH_UINT8 u08DetailPreWeight3;// Detail pre_weight3 at 1/2 inttMax | [0x0-0xf]
    FH_UINT8 u08EdgePreWeight0;// Edge pre_weight0 at 1/16 inttMax | [0x0-0xf]
    FH_UINT8 u08EdgePreWeight1;// Edge pre_weight1 at 1/8 inttMax | [0x0-0xf]
    FH_UINT8 u08EdgePreWeight2;// Edge pre_weight2 at 1/4 inttMax | [0x0-0xf]
    FH_UINT8 u08EdgePreWeight3;// Edge pre_weight3 at 1/2 inttMax | [0x0-0xf]
    FH_UINT16 u16LightGainThl;// Lower gain threshold for brightness-dependent sharpening strength, in multiples | [0x0-0xfff]
    FH_UINT16 u16LightGainThh;// Upper gain threshold for brightness-dependent sharpening strength, in multiples | [0x0-0xfff]
    FH_UINT8 u08Light0PstrThl;// Brightness level 0 positive strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light1PstrThl;// Brightness level 1 positive strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light2PstrThl;// Brightness level 2 positive strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light3PstrThl;// Brightness level 3 positive strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light0PstrThh;// Brightness level 0 positive strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light1PstrThh;// Brightness level 1 positive strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light2PstrThh;// Brightness level 2 positive strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light3PstrThh;// Brightness level 3 positive strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light0NstrThl;// Brightness level 0 negative strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light1NstrThl;// Brightness level 1 negative strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light2NstrThl;// Brightness level 2 negative strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light3NstrThl;// Brightness level 3 negative strength at gain <= gain_thl, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light0NstrThh;// Brightness level 0 negative strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light1NstrThh;// Brightness level 1 negative strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light2NstrThh;// Brightness level 2 negative strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8 u08Light3NstrThh;// Brightness level 3 negative strength at gain > gain_thh, U4.4 | [0x0-0xff]
    FH_UINT8  u08NoiseThMap[GAIN_NODES];     // Noise threshold at different noise levels | [0~0xff]
    FH_UINT8  u08PgainMap[GAIN_NODES];       // White edge strength at different noise levels, U2.6 | [0~0xff]
    FH_UINT8  u08NgainMap[GAIN_NODES];       // Black edge strength at different noise levels, U2.6 | [0~0xff]
    FH_UINT8  u08DetailWeightMap[GAIN_NODES];// Detail filter coefficient at different noise levels | [0~0xf]
    FH_UINT8  u08EdgeWeightMap[GAIN_NODES];  // Edge LUT coefficient at different noise levels | [0~0xf]
    FH_UINT8  u08NoiseWeightMap[GAIN_NODES]; // Detail filter coefficient at different noise levels | [0~0xf]
    FH_UINT8  u08DetailLutNumMap[GAIN_NODES];// Edge filter coefficient at different noise levels | [0~0x7]
    FH_UINT8  u08EdgeLutNumMap[GAIN_NODES];  // LUT coefficient selection at different noise levels | [0~0x7]
    FH_UINT8  u08DetailFNumMap[GAIN_NODES];  // Detail filter coefficient selection at different noise levels | [0~0x3]
    FH_UINT8  u08EdgeFNumMap[GAIN_NODES];    // Edge filter coefficient selection at different noise levels | [0~0x3]
    FH_UINT16 u16LightDeGainThl;// Lower gain threshold for brightness-dependent detail sharpening strength, in multiples | [0x0-0xfff]
    FH_UINT16 u16LightDeGainThh;// Upper gain threshold for brightness-dependent detail sharpening strength, in multiples | [0x0-0xfff]
    FH_UINT8  u8DeLightPstrThl[6];// Positive strength offsets for brightness levels 1~6 at gain <= gain_thl; larger values reduce strength | [0x0-0xff]
    FH_UINT8  u8DeLightPstrThh[6];// Positive strength offsets for brightness levels 1~6 at gain > gain_thh; larger values reduce strength | [0x0-0xff]
    FH_UINT8  u8DeLightNstrThl[6];// Negative strength offsets for brightness levels 1~6 at gain <= gain_thl; larger values reduce strength | [0x0-0xff]
    FH_UINT8  u8DeLightNstrThh[6];// Negative strength offsets for brightness levels 1~6 at gain > gain_thh; larger values reduce strength | [0x0-0xff]
    FH_UINT16 u16LightEdgeGainThl;// Lower gain threshold for brightness-dependent edge sharpening strength, in multiples | [0x0-0xfff]
    FH_UINT16 u16LightEdgeGainThh;// Upper gain threshold for brightness-dependent edge sharpening strength, in multiples | [0x0-0xfff]
    FH_UINT8  u8EdgeLightPstrThl[6];// Positive strength offsets for brightness levels 1~6 at gain <= gain_thl; larger values reduce strength | [0x0-0xff]
    FH_UINT8  u8EdgeLightPstrThh[6];// Positive strength offsets for brightness levels 1~6 at gain > gain_thh; larger values reduce strength | [0x0-0xff]
    FH_UINT8  u8EdgeLightNstrThl[6];// Negative strength offsets for brightness levels 1~6 at gain <= gain_thl; larger values reduce strength | [0x0-0xff]
    FH_UINT8  u8EdgeLightNstrThh[6];// Negative strength offsets for brightness levels 1~6 at gain > gain_thh; larger values reduce strength | [0x0-0xff]
} ISP_APC_CFG;

typedef struct _ISP_APC_MT_CFG_S_ {
    FH_BOOL bApcMtEn;     // APC linkage enable: 0: Off, 1: On |[0-0x1]
    FH_BOOL bApcMtMode;   // APC linkage mode: 0: manual, 1: gain mapping |[0-0x1]
    FH_UINT8 u08MtStr;    // Linkage strength; larger values blur moving areas more |[0~0xff]
    FH_SINT16 s16MtOffset;// Linkage offset; larger values blur moving areas more |[-256~255]
    FH_UINT8 u08MtStrMap[GAIN_NODES];// Linkage strength |[0~0xff]
} ISP_APC_MT_CFG;

/**|YCNR|**/
typedef struct _ISP_YNR_CFG_S_ {
    FH_BOOL bYnrEn;  // YNR control enable | [0~1]
    FH_BOOL bGainMappingEn;  // ynr gainMapping control mode: 0:gain mapping OFF 1:gainMapping ON | [0~1]
    FH_BOOL bCtrlMode;  // YNR mode: 0 = weak, 1 = strong | [0~1]
    FH_UINT8 u08YnrThSlope0; // High-frequency mapping slope | [0~0xff]
    FH_UINT8 u08YnrThSlope2; // Mid-frequency mapping slope | [0~0xff]
    FH_UINT8 u08YnrThSlope1; // Low-frequency mapping slope | [0~0xff]
    FH_UINT8 u08MergeWeight;  // Blending weight between denoised result and original input; larger values give more original input and weaker denoising | [0~0xff]
    FH_UINT8 u08YnrThStr0; // YNR high-frequency noise reduction level | [0~0xff]
    FH_UINT8 u08YnrThStr1; // YNR mid-frequency noise reduction level | [0~0xff]
    FH_UINT8 u08YnrThStr2; // YNR low-frequency noise reduction level | [0~0xff]
    FH_UINT16 u08Thl0[16];  // YNR brightness threshold (high-frequency component) | [0~0xff]
    FH_UINT16 u08Thl1[16];  // YNR brightness threshold (mid-frequency component) | [0~0xff]
    FH_UINT16 u08Thl2[16];  // YNR brightness threshold (low-frequency component) | [0~0xff]
    FH_UINT8 u08YnrMergeWeightMap[GAIN_NODES];  // Blending weight at different noise levels | [0~0xff]
    FH_UINT8 u08YnrThSlope0Map[GAIN_NODES]; // Mapping slope at different noise levels (high frequency) | [0~0xff]
    FH_UINT8 u08YnrThSlope1Map[GAIN_NODES]; // Mapping slope at different noise levels (mid frequency) | [0~0xff]
    FH_UINT8 u08YnrThSlope2Map[GAIN_NODES]; // Mapping slope at different noise levels (low frequency) | [0~0xff]
    FH_UINT16 u08YnrThStr0Map[GAIN_NODES];  // Luma noise reduction strength at different noise levels (high frequency) | [0~0xff]
    FH_UINT16 u08YnrThStr1Map[GAIN_NODES];  // Luma noise reduction strength at different noise levels (mid frequency) | [0~0xff]
    FH_UINT16 u08YnrThStr2Map[GAIN_NODES];  // Luma noise reduction strength at different noise levels (low frequency) | [0~0xff]
} ISP_YNR_CFG;

typedef struct _ISP_YNR_MT_CFG_S_ {
    FH_BOOL bCoefEn; // YNR and NR3D linkage enable: 0 = off, 1 = on
    FH_BOOL bCoefGainMappingEn;// ynr mt gainMapping control mode: 0:gain mapping OFF 1:gainMapping ON | [0~1]
    FH_UINT8 u08MtCoeff0;  // First YNR/NR3D linked denoising coeff breakpoint, small motion | [0~0xff]
    FH_UINT8 u08MtCoeff1;  // Second YNR/NR3D linked denoising coeff breakpoint, large motion | [0~0xff]
    FH_UINT8 u08YnrMtStrM0;  // First YNR/NR3D linked denoising strength, small motion | [0~0xff]
    FH_UINT8 u08YnrMtStrM1;  // Second YNR/NR3D linked denoising strength, large motion | [0~0xff]
    FH_UINT8 u08YnrMtStr0Map[GAIN_NODES];  // Motion noise reduction level (small motion) | [0~0xff]
    FH_UINT8 u08YnrMtStr1Map[GAIN_NODES];  // Motion noise reduction level (large motion) | [0~0xff]
} ISP_YNR_MT_CFG;

typedef struct _ISP_CNR_CFG_S_
{
    FH_BOOL  bCnrEn;           // Chroma noise reduction enable | [0-0x1]
    FH_UINT8 u08CnrStr;        // Chroma noise reduction strength | [0-0xff]
	FH_UINT8 u08ColThh;        // Upper saturation threshold; SatThH>SatThL. Larger values improve saturation protection but weaken denoising |[0~0xff]
	FH_UINT8 u08ColThl;        // Lower saturation threshold; smaller values improve saturation protection but weaken denoising |[0-0xff]
    FH_BOOL  bGainMappingEn;   // 0: manual, 1: gain mapping | [0~1]
    FH_UINT8 u08StrMap[GAIN_NODES]; // Chroma noise level at different gains, for gainMapping mode | [0~0xff]
    FH_UINT8 u08ColThlMap[GAIN_NODES];// Lower saturation threshold |[0~0xff]
    FH_UINT8 u08ColThhMap[GAIN_NODES];// Upper saturation threshold |[0~0xff]
} ISP_CNR_CFG;

typedef struct _ISP_CNR_MT_CFG_S_
{
	FH_BOOL bCnrMtEn;        // CNR linkage enable: 0 = off, 1 = on |[0-0x1]
	FH_BOOL bCnrMtStrMode;   // CNR linkage strength mode: 0 = manual, 1 = gain mapping |[0-0x1]
	FH_UINT8 u08CnrMtColStr; // CNR linkage saturation protection strength |[0~0xf]
	FH_UINT8 u08CnrMtStr;    // CNR linkage strength; larger values increase chroma denoising in moving areas | [0-0xff]
	FH_SINT16 s16CnrMtOffset;// CNR linkage offset; larger values increase overall chroma denoising |[-254 - 255]
    FH_UINT8 u08MtStrMap[GAIN_NODES]; // CNR linkage strength level | [0-0xff]
} ISP_CNR_MT_CFG;

/**|DEHAZE|**/
typedef struct _ISP_DEHAZE_CFG_S_
{
	FH_BOOL bDehazeHwEn;                    // Dehaze hardware switch |[0-0x1]
	FH_UINT8 u08DehazeStr;                  // Overall dehaze strength in manual mode; larger values give stronger dehazing |[0-0xff]
	FH_BOOL bPresetLut;                     // 0: built-in LUT map, 1: custom LUT map |[0-0x1]
	FH_BOOL bGainMappingEn;                 // Control mode: 0: manual, 1: gain mapping |[0-0x1]
	FH_UINT8 u08DehazeStrMap[GAIN_NODES];   // Dehaze strength level |[0-0xff]
	FH_UINT16 u16DehazeLutData[33][2];      // Dehaze strength map by brightness, 66 entries; normally weaker in dark areas and stronger in bright areas. The final 65th/66th entries are 0x00000fff and need not be configured |[0-0xfff]
} ISP_DEHAZE_CFG;

typedef struct _ISP_DE_CFG_S_
{
	FH_BOOL bDarkEnhanceEn;                 // Dark enhancement switch, mutually exclusive with dehazing |[0-0x1]
	FH_UINT8 u08DeStr;                      // Dark enhancement strength; larger values give stronger enhancement |[0-0xff]
	FH_UINT8 u08GainThl;                    // Lower gain limit for dark enhancement, minimum 1x |[0x1-0xff]
	FH_UINT8 u08GainThh;                    // Upper gain limit for dark enhancement; must satisfy u08GainThh > u08GainThl |[0x2-0xff]
} ISP_DE_CFG;

/**|PURPLE|**/
typedef struct _ISP_PURPLEFRI_CFG_S_
{
    FH_BOOL bPurpleEn; // Purple fringe correction enable | [0-0x1]
    FH_SINT8 s08Shiftbits; // Correction strength adjustment: shift saturation left for positive values or right for negative values, range [-8,3] | [-8,3]
    FH_BOOL   bSatcorrenable; // Saturation correction enable | [0~1]
    FH_UINT16 u16Rollangle;   // Rotation factor, in degrees | [0-0x1ff]
    FH_UINT16 u16Adjangle;    // Adjustment area factor, in degrees | [0-0x1ff]
    FH_UINT16 u16Ygapth; // Minimum threshold for the difference between maximum and minimum luma in a 7x7 window, YMax-YMin>=YGapTh | [0-0x3ff]
    FH_UINT16 u16Yth;    // Minimum threshold for maximum luma in a 7x7 window, YMax >= YTh | [0-0x3ff]
    FH_UINT16 u16Expoth; // Maximum luma threshold, Y<ExpoTh | [0-0x3ff]
    FH_SINT16 s16Ulth;   // Minimum rotated chroma U' threshold, U'>ULth | [-512-511]
    FH_SINT16 s16Uhth;   // Maximum rotated chroma U' threshold, U'<UHth | [-512-511]
    FH_UINT16 u16Satthh; // Maximum saturation threshold, Sat(YMax)< SatThH | [0-0x3ff]
    FH_UINT16 u16Satthl; // Minimum saturation threshold, Sat> SatThL | [0-0x3ff]
} ISP_PURPLEFRI_CFG;

/**|LC|**/
typedef struct _ISP_LC_CFG_S_
{
    FH_BOOL   bLc0En;   // Enable first chroma adjustment | [0x0-0x1]
    FH_UINT8  u08Gain0; // Center gain: 0.6-3.98 (0x27-0xff; values below 0x27 treated as 0x27), U2.6 | [0x0-0xff]
    FH_UINT8  u08Alpha0; // Adjustment range angle alpha: 15-89 (0x0f-0x59; values clamped to this range) | [0x0-0xff]
    FH_UINT16 u16Theta0; // Centerline angle theta: 0-359 (0x0-0x167; values above 0x167 treated as 0x167) | [0x0-0x1ff]
    FH_BOOL   bLc1En;    // Enable second chroma adjustment | [0x0-0x1]
    FH_UINT8  u08Gain1;  // Center gain: 0.6-3.98 (0x27-0xff; values below 0x27 treated as 0x27), U2.6 | [0x0-0xff]
    FH_UINT8  u08Alpha1; // Adjustment range angle alpha: 15-89 (0x0f-0x59; values clamped to this range) | [0x0-0xff]
    FH_UINT16 u16Theta1; // Centerline angle theta: 0-359 (0x0-0x167; values above 0x167 treated as 0x167) | [0x0-0x1ff]
    FH_BOOL   bLc2En;    // Enable third chroma adjustment | [0x0-0x1]
    FH_UINT8  u08Gain2;  // Center gain: 0.6-3.98 (0x27-0xff; values below 0x27 treated as 0x27), U2.6 | [0x0-0xff]
    FH_UINT8  u08Alpha2; // Adjustment range angle alpha: 15-89 (0x0f-0x59; values clamped to this range) | [0x0-0xff]
    FH_UINT16 u16Theta2; // Centerline angle theta: 0-359 (0x0-0x167; values above 0x167 treated as 0x167) | [0x0-0x1ff]
} ISP_LC_CFG;

/**|AF|**/
//----------------AF-------------------
typedef struct _ISP_AF_FILTER_S
{
    FH_UINT8  afStatChannel;       // Statistics channel: 0~3 correspond to C0/C1/C2/C3; for RGGB Bayer these correspond to R/G/G/B | [0~3]
    FH_UINT8  afStatHFilterMode;   // Horizontal filter mode | [0~0x1]
    FH_UINT16 afGMapX[2];          // X coordinates of the gMap three-segment curve breakpoints | [0~0xffff]
    FH_UINT16 afGmapS[3];          // Slopes of the gMap three-segment curve | [0~0x3ff]
    FH_UINT16 afLumTl;            // Lower brightness threshold for brightness statistics | [0~0xfff]
    FH_UINT16 afLumTh;            // Upper brightness threshold for brightness statistics | [0~0xfff]
    FH_SINT8  afPreFilterCoe[7];   // Prefilter coefficients | [0~0xf]
    FH_UINT16 afPreFilterMul;      // Prefilter multiplier | [0-0x3ff]
    FH_UINT16 afPreFilterShift;    // Prefilter shift factor | [0~0xf]
    FH_SINT8  afVfilter0[25];      // Vertical filter 0 coefficients | [0~0xf]
    FH_UINT16 afVFilter0Shift;     // Vertical filter 0 shift factor | [0~0xf]
    FH_UINT16 afVFilter0T;         // Vertical filter 0 threshold | [0~0xfff]
    FH_SINT8  afVfilter1[25];      // Vertical filter 1 coefficients | [0~0xf]
    FH_UINT16 afVFilter1Shift;     // Vertical filter 1 shift factor | [0~0xf]
    FH_UINT16 afVFilter1T;         // Vertical filter 1 threshold | [0~0xfff]
    FH_BOOL   afHfilter0En[3];     // Horizontal filter 0 stage 1/2/3 enable | [0~1]
    FH_UINT8  afHfilter0Gain;      // Horizontal filter 0 gain | [0~0xff]
    FH_UINT16 afHFilter0T;         // Horizontal filter 0 threshold | [0~0xfff]
    FH_SINT16 afHFilter0Offset;    // Horizontal filter 0 output offset | [0~0x1fff]
    FH_UINT8  afHFilter0Shift[7];  // Horizontal filter 0 shift factors | [0~0xf]
    FH_UINT16 afHFilter0C[6];      // Horizontal filter 0 coefficients C | [0~0x7ff]
    FH_UINT16 afHFilter0D[6];      // Horizontal filter 0 coefficients D | [0~0x7ff]
    FH_BOOL   afHfilter1En[3];     // Horizontal filter 1 stage 1/2/3 enable | [0~1]
    FH_UINT8  afHfilter1Gain;      // Horizontal filter 1 gain | [0~0xff]
    FH_UINT16 afHFilter1T;         // Horizontal filter 1 threshold | [0~0xfff]
    FH_SINT16 afHFilter1Offset;    // Horizontal filter 1 output offset | [0~0x1fff]
    FH_UINT8  afHFilter1Shift[7];  // Horizontal filter 1 shift factors | [0~0xf]
    FH_UINT16 afHFilter1C[6];      // Horizontal filter 1 coefficients C | [0~0x7ff]
    FH_UINT16 afHFilter1D[6];      // Horizontal filter 1 coefficients D | [0~0x7ff]

} ISP_AF_FILTER;

typedef struct _ISP_AF_STAT_ADDR_S
{
    FH_UINT32 startAddr;      // AF statistics storage address | [0~0xffffffff]
} ISP_AF_STAT_ADDR;

/**|GME|**/
typedef struct _ISP_GME_PARAM_S_
{
    FH_SINT32 s32x; // x vector | [0~0xffffffff]
    FH_SINT32 s32y; // y vector | [0~0xffffffff]
} ISP_GME_PARAM;

/**|WDR|**/

typedef struct _ISP_WDR_MERGE_CFG_
{
    FH_UINT16 u16MergeX0; // First merge curve point, X coordinate | [0~0xffff]
    FH_UINT16 u16MergeX1; // Second merge curve point, X coordinate | [0~0xffff]
    FH_UINT16 u16MergeX2; // Third merge curve point, X coordinate | [0~0xffff]
    FH_UINT16 u16MergeX3; // Fourth merge curve point, X coordinate | [0~0xffff]
    FH_UINT16 u16MergeY0; // First merge curve point, Y coordinate | [0~0xffff]
    FH_UINT16 u16MergeY1; // Second merge curve point, Y coordinate | [0~0xffff]
    FH_UINT16 u16MergeY2; // Third merge curve point, Y coordinate | [0~0xffff]
    FH_UINT16 u16MergeY3; // Fourth merge curve point, Y coordinate | [0~0xffff]
} ISP_WDR_MERGE_CFG;

typedef struct _ISP_WDR_CFG_S_
{
    FH_BOOL bWdrEn;             // WDR control enable | [0-0x1]
    FH_BOOL bShowHist;          // Print histogram statistics: 0 = off, 1 = on | [0~1]
    FH_BOOL bMode;              // 0 = WDR mode, 1 = non-WDR mode | [0~1]
    FH_BOOL  bAutoAdjustEn;     // Enable automatic exposure ratio adjustment | [0~1]
    FH_UINT8 u08SframeCorrMode; // Short-frame brightness correction: 0 = automatic curve, 1 = user-defined curve set through API | [0~1]
    FH_UINT8 u08MergeCurveMode; // Long/short frame merge curve: 0 = built-in curve selected by pre_curve_idx, 1 = user-defined curve set through API | [0~1]
    FH_UINT16 u16SensorOutputMax;  // Maximum sensor output, used for data path normalization | [0-0xfff]
    FH_UINT16 u16SframeCorrTiming; // Short-frame brightness correction timing relative to short-frame intt: 0 = same frame, otherwise delayed 1/2/3 frames | [0-0x3]
    FH_UINT8  u08ExposureRatio;    // Long/short exposure ratio when auto_adjust_en = 0 (6~64x) | [0-0xff]
    FH_UINT8  u08ExposureRatioMin; // Minimum long/short exposure ratio when auto_adjust_en = 1, at least 6 | [0-0xff]
    FH_UINT8  u08ExposureRatioMax; // Maximum long/short exposure ratio when auto_adjust_en = 1, at most 64 | [0-0xff]
    FH_UINT16 u16WdrDc;            // WDR DC value | [0-0xfff]
    FH_UINT8  u08WdrMergeCfg;      // WDR merge curve configuration: 0 = merged output, 1 = long frame only, 2 = short frame only | [0-0x3]
    FH_UINT8  u08PreCurveIdx;      // Preset merge curve | [0-0x3]
    FH_UINT16 u16LfOverexpRatioThh; // Upper long-frame overexposure ratio threshold (percent), U6.6 | [0-0xfff]
    FH_UINT16 u16LfOverexpRatioThl; // Lower long-frame overexposure ratio threshold (percent), U6.6 | [0-0xfff]
    FH_UINT16 u16SfOverexpRatioTh;  // Short-frame overexposure ratio threshold (percent), U2.10 | [0-0xfff]
    FH_UINT16 u16GainTh;            // Gain threshold | [0-0xfff]
} ISP_WDR_CFG;

/**|POST_GAIN|**/
typedef struct _ISP_POST_GAIN_CFG_S
{
    FH_UINT16 rGain;        // R component gain | [0-0xfff]
    FH_UINT16 gGain;        // G component gain | [0-0xfff]
    FH_UINT16 bGain;        // B component gain | [0-0xfff]
    FH_UINT16 rOffset;      // R component black-level compensation | [0-0xfff]
    FH_UINT16 gOffset;      // G component black-level compensation | [0-0xfff]
    FH_UINT16 bOffset;      // B component black-level compensation | [0-0xfff]
} ISP_POST_GAIN_CFG;
/**|RGBA|**/
typedef struct _RGBA_ABAL_CFG_S_
{
    FH_UINT8 abalSpeed;          // Abal adjustment speed | [0~0xf]
    FH_UINT8 abalThl;            // Abal no-adjustment threshold | [0~0xf]
    FH_UINT8 abalThh;            // Abal adjustment start threshold | [0~0xf]
    FH_UINT8 abalStabTime;       // Abal stabilization time | [0~0xff]
    FH_UINT8 abalStep;           // Abal adjustment step | [0~0xf]
    FH_UINT8 abalTargetStabTime; // AbalTarget stabilization time | [0~0xff]
    FH_UINT8 abalTargetThr;      // AbalTarget adjustment threshold | [0~0xf]
} RGBA_ABAL_CFG;

typedef struct _RGBA_WEIGHT_CFG_S_
{
    FH_UINT8  W2Speed;    // W2 adjustment speed | [0~0xf]
    FH_UINT8  W2Thl;      // W2 no-adjustment threshold | [0~0xf]
    FH_UINT8  W2Thh;      // W2 adjustment start threshold | [0~0xf]
    FH_UINT8  W2StabTime; // W2 stabilization time | [0~0xf]
    FH_UINT8  W2Step;     // W2 adjustment step | [0~0xf]
    FH_UINT8  W2AThl;     // Upper gain threshold for W2 calculation | [0~0x7f]
    FH_UINT8  W2AThh;     // Lower gain threshold for W2 calculation | [0~0x7f]
    FH_UINT16 W2GThl;     // Lower infrared threshold for W2 calculation | [0~0x7f]
    FH_UINT16 W2GThh;     // Upper infrared threshold for W2 calculation | [0~0x7f]
} RGBA_WEIGHT_CFG;

typedef struct _RGBA_CCM_TABLE_S_
{
    FH_UINT16 RgbaCcmTable[2][16]; // RGBA CCM matrix coefficients | [-4096~4095]
} RGBA_CCM_TABLE;

typedef struct _RGBA_CONVERT_TH_S_
{
    FH_UINT16 convThl; // Format conversion module LUT upper threshold | [0~0xffff]
    FH_UINT16 convThh; // Format conversion module LUT lower threshold | [0~0xffff]
} RGBA_CONVERT_TH;

typedef struct _RGBA_ENHANCE_TH_S_
{
    FH_UINT16 enhThl; // Brightness/sharpness enhancement module lower brightness threshold | [0~0xffff]
    FH_UINT16 enhThh; // Brightness/sharpness enhancement module upper brightness threshold | [0~0xffff]
} RGBA_ENHANCE_TH;

typedef struct _RGBA_ETH_S_
{
    FH_UINT16 eThl; // Lower edge strength limit | [0~0xffff]
    FH_UINT16 eThh; // Upper edge strength limit | [0~0xffff]
} RGBA_ETH;

typedef struct _RGBA_EGAIN_CFG_S_
{
    FH_UINT8 egainR; // Brightness/sharpness enhancement module R channel gain | [0~0xff]
    FH_UINT8 egainG; // Brightness/sharpness enhancement module G channel gain | [0~0xff]
    FH_UINT8 egainB; // Brightness/sharpness enhancement module B channel gain | [0~0xff]
} RGBA_EGAIN_CFG;

typedef struct _RGBA_DEFAULT_CFG_S_
{
    FH_BOOL         bRgbaEn;     // RGBA control enable | [0~1]
    FH_BOOL         bIrmode;     // Abal enable | [0~1]
    FH_BOOL         bFirFrm;     // First-frame flag | [0~1]
    RGBA_ABAL_CFG   abalParam;   // Abal parameters | [RGBA_ABAL_CFG]
    RGBA_WEIGHT_CFG weightParam; // W2 parameters | [RGBA_WEIGHT_CFG]
    RGBA_CCM_TABLE  ccmTab;      // CCM matrix table | [RGBA_CCM_TABLE]
    RGBA_CONVERT_TH convTh;      // Format conversion LUT threshold parameters | [RGBA_CONVERT_TH]
    RGBA_ENHANCE_TH enhTh;       // Brightness/sharpness threshold parameters | [RGBA_ENHANCE_TH]
    RGBA_ETH        eTh;         // Edge strength parameters | [RGBA_ETH]
    RGBA_EGAIN_CFG  egain;       // Per-channel brightness/sharpness enhancement gain parameters | [RGBA_EGAIN_CFG]
} RGBA_DEFAULT_CFG;

typedef struct _RGBA_CURR_INFO_S_
{
    FH_UINT16 u08RBalGainPre;   // Previous frame's RBalGain | [0~0xffff]
    FH_UINT8  u08RBalCnt;       // Current RBal stabilization time count | [0~0xff]
    FH_UINT8  u08RBalTargetCnt; // Current RBal target stabilization time count | [0~0xff]
    FH_UINT16 u16W2Pre;         // Previous frame's CCM2 weight | [0~0x7fff]
    FH_UINT16 u16W2Cnt;         // W2 stabilization time count | [0~0xff]
} RGBA_CURR_INFO;

typedef enum _RGBA_CMD_KEY_S_ {
    SET_RGBA_DEFAULT   = 0x0, // Configure RGBA driver registers
    SET_RGBA_EN        = 0x1, // RGBA strategy enable switch
    SET_RGBA_FIRFRM    = 0x2, // Configure RGBA first-frame flag
    SET_RGBA_IRMODE    = 0x3, // Abal enable
    SET_ABAL_PARA      = 0x4, // Configure Abal driver parameters
    SET_WEIGHT_PARA    = 0x5, // Configure W2 driver parameters
    SET_RGBA_CCM_TABLE = 0x6, // Configure RGBA CCM matrix
    SET_CONVERT_TH     = 0x7, // Configure format conversion LUT thresholds
    SET_ENHANCE_TH     = 0x8, // Configure brightness/sharpness thresholds
    SET_ETH            = 0x9, // Configure edge strength thresholds
    SET_EGAIN          = 0xa, // Configure RGB channel brightness/sharpness enhancement gain
    RGBA_CMD_KEY_DUMMY =0xffffffff,
} RGBA_CMD_KEY;

typedef struct _RGBA_STAT_INFO_S_
{
    struct rgba_blk_info
    {
        FH_UINT32 R_sum;  // RGBA statistics R sum | [0~0xffffffff]
        FH_UINT32 G_sum;  // RGBA statistics G sum | [0~0xffffffff]
        FH_UINT32 B_sum;  // RGBA statistics B sum | [0~0xffffffff]
        FH_UINT32 A_sum;  // RGBA statistics A sum | [0~0xffffffff]
        FH_UINT32 IR_sum; // RGBA statistics IR sum | [0~0xffffffff]
        FH_UINT32 cnt;    // RGBA statistics count | [0~0xffffffff]
    } blk_rgba[32];
} RGBA_STAT_INFO;

typedef struct _RGBA_DPC_CFG_S
{
    FH_BOOL   bRGBADpcEn;              // DPC enable in RGBA mode | [0~1]
    FH_BOOL   bGainMappingEn;          // 0: manual, 1: gain mapping | [0~1]
    FH_UINT8  u08DpcMode;              // 0:all close;1:white pixel correct open;2.black pixel correct open;3.all open.
    FH_UINT8  u08ModeIdx;              // Defective-pixel correction strength | [0~2]
    FH_UINT8  u08Str;                  // NR2D noise reduction strength, U1.3 | [0-0xf]
    FH_UINT8  u08wdc;                  // Manual white-pixel threshold | [0-0xff]
    FH_UINT8  u08bdc;                  // Manual black-pixel threshold | [0-0xff]
    FH_UINT8  u08ThhIR;                // Upper IR channel ratio threshold | [0~0x3f]
    FH_UINT8  u08ThlIR;                // Lower IR channel ratio threshold | [0~0xf]
    FH_UINT8  u08ThhG;                 // Upper G channel ratio threshold | [0~0x3f]
    FH_UINT8  u08ThlG;                 // Lower G channel ratio threshold | [0~0xf]
    FH_UINT16 u16DiffMin;              // Minimum amount of change | [0~0x3ff]
    FH_UINT8  u08DiffShift;            // Shift value for amount of change | [0~0xf]
    FH_UINT8  u08Strenght[GAIN_NODES]; // Includes: mode, w_s, b_s
    FH_UINT8  u08WhiteThr[GAIN_NODES]; // White-pixel DC threshold
    FH_UINT8  u08BlackThr[GAIN_NODES]; // Black-pixel threshold
} RGBA_DPC_CFG;

/**|SMART IR|**/
typedef struct _SMART_IR_CFG_S
{
    FH_UINT16 u16gainDay2Night; // Day-to-night gain threshold, Bayer sensor | [0~0xffff]
    FH_UINT16 u16gainNight2Day; // Night-to-day gain threshold, Bayer sensor | [0~0xffff]
    FH_UINT16 u16lumaDay2Night; // Day-to-night gain threshold, RGBIR sensor | [0~0xfff]
    FH_UINT16 u16lumaNight2Day; // Night-to-day gain threshold, RGBIR sensor | [0~0xfff]
} SMART_IR_CFG;

/**|FC|**/

typedef struct _FC_CFG_S
{
    FH_UINT8 str; // False-color suppression strength | [0~0xff]
    FH_UINT16 u16OffsetT; // Texture information offset | [0~0xffff]
    FH_UINT16 u16OffsetY; // Brightness information offset | [0~0xffff]
} FC_CFG;

/**|LCE|**/
typedef struct _ISP_LCE_CFG_S_ {
	FH_BOOL bMergecurvemode;  // 0: built-in MERGE table, 1: user-defined MERGE table || [0~1]
	FH_UINT8 u08Mergecurvenum;// Four curves, 0-3, available only in built-in mode || [0~3]
	FH_BOOL bGainMappingEn;   // LCE control mode || [0~1]
	FH_BOOL bLceHwEn;         // Hardware switch || [0~1]
	FH_BOOL bMergesel;        // Blend result with original input: 0 = no, 1 = yes || [0~1]
	FH_UINT8 u08Kneex1;       // Weight LUT second point X coordinate; first point fixed at 0 || [0~0xf]
	FH_UINT8 u08Kneex2;       // Weight LUT third point X coordinate |[0~0xf]
	FH_UINT8 u08Kneex3;       // Weight LUT fourth point X coordinate |[0~0xf]
	FH_UINT8 u08Kneex4;       // Weight LUT fifth point X coordinate; sixth point fixed at 1023 |[0~0xf]
	FH_UINT8 u08Kneey0;       // Weight LUT first point Y coordinate |[0~0xf]
	FH_UINT8 u08Kneey1;       // Weight LUT second point Y coordinate |[0~0xf]
	FH_UINT8 u08Kneey2;       // Weight LUT third point Y coordinate |[0~0xf]
	FH_UINT8 u08Kneey3;       // Weight LUT fourth point Y coordinate |[0~0xf]
	FH_UINT8 u08Kneey4;       // Weight LUT fifth point Y coordinate |[0~0xf]
	FH_UINT8 u08Kneey5;       // Weight LUT sixth point Y coordinate |[0~0xf]
	FH_UINT8 u08LceStr;       // Local contrast strength |[0~0xf]
	FH_UINT8 u08Cgain;        // Chroma compensation factor; larger values increase saturation more, U.6 |[0~0xf]
	FH_UINT8 u08Coffset;      // Chroma offset mainly for dark areas; larger values reduce dark-area chroma compensation and chroma noise |[0~0xf]
    FH_UINT8 u08StrMap[GAIN_NODES];// Local contrast strength |[0~0xf]
    FH_UINT8 u08CgainMap[GAIN_NODES];// Chroma compensation factor |[0~0xf]
    FH_UINT8 u08CoffsetMap[GAIN_NODES];// Chroma offset factor |[0~0xf]
} ISP_LCE_CFG;


/**|STATISTICS|**/
typedef struct _ISP_STAT_WIN_S_
{
    FH_UINT16 winHOffset;  // Statistics window horizontal offset | [0~PicW]
    FH_UINT16 winVOffset;  // Statistics window vertical offset | [0~PicH]
    FH_UINT16 winHSize;    // Statistics window width | [0~(PicW-winHOffset)]
    FH_UINT16 winVSize;    // Statistics window height | [0~(PicH-winVOffset)]
} ISP_STAT_WIN;

typedef struct _ISP_STAT_WIN1_S_
{
    FH_UINT16 winHOffset;  // Statistics window horizontal offset | [0~0xfff]
    FH_UINT16 winVOffset;  // Statistics window vertical offset | [0~0xfff]
    FH_UINT16 winHSize;    // Total statistics window width, winHOffset+winHSize<=picW | [0~0xfff]
    FH_UINT16 winVSize;    // Total statistics window height, winHOffset+winHSize<=picH | [0~0xfff]
    FH_UINT8 winHCnt;      // Number of global statistics windows horizontally | [1~32]
    FH_UINT8 winVCnt;      // Number of global statistics windows vertically | [1~32]
} ISP_STAT_WIN1;

typedef struct _ISP_AE_STAT_CFG_S_
{
    ISP_STAT_WIN stStatWin;  // Statistics window configuration | [ISP_STAT_WIN]
} ISP_AE_STAT_CFG;


typedef struct _ISP_AE_STAT_S_
{
    FH_UINT32 u32SumLuma[9];  // AE statistics sum | [0~0xffffffff]
    FH_UINT32 u32Cnt[9];      // AE statistics count | [0~0xffffffff]
} ISP_AE_STAT;

typedef struct _ISP_AF_WIN_INFO_S
{
    ISP_STAT_WIN stStatWin;    // Statistics window 0 configuration; windows 0 and 1 must not overlap | [ISP_STAT_WIN]
    ISP_STAT_WIN1 stStatWin1;  // Statistics window 1 configuration; at most 4 windows in each direction and each window width and height at most 0x1ff | [ISP_STAT_WIN1]
} ISP_AF_STAT_CFG;

typedef struct _ISP_AF_STAT_PIXEL_S
{
    FH_UINT32 line_e;    // Even-row statistics result | [0~0x3fffffff]
    FH_UINT32 line_o;    // Odd-row statistics result | [0~0x3fffffff]
    FH_UINT32 column_e;  // Even-column statistics result | [0~0x3fffffff]
    FH_UINT32 column_o;  // Odd-column statistics result | [0~0x3fffffff]
    FH_UINT32 cnt;  // Count above the configured threshold in the window | [0~0x3ffff]
    FH_UINT32 sum;  // Sum of values above the configured threshold in the window | [0~0x3fffffff]
} ISP_AF_STAT_DATA;

typedef struct _ISP_AF_STAT_S
{
    ISP_AF_STAT_DATA stat_win1[16];  // AF window 1 statistics | [ISP_AF_STAT_DATA]
    ISP_AF_STAT_DATA stat_win0;      // AF window 0 statistics | [ISP_AF_STAT_DATA]
} ISP_AF_STAT;

typedef struct _AWB_BLOCK_STAT_S_
{
    FH_UINT32 u32AwbBlockR;    // AWB R component sum | [0~0xffffffff]
    FH_UINT32 u32AwbBlockG;    // AWB G component sum | [0~0xffffffff]
    FH_UINT32 u32AwbBlockB;    // AWB B component sum | [0~0xffffffff]
    FH_UINT32 u32AwbBlockCnt;  // AWB statistics count | [0~0xffffffff]
} AWB_BLOCK_STAT;

typedef struct _ISP_AWB_STAT1_S_
{
    AWB_BLOCK_STAT stBlkStat[9];  // AWB 3*3 statistics | [AWB_BLOCK_STAT]
} ISP_AWB_STAT;

typedef struct _ISP_AWB_STAT_CFG_S_
{
    ISP_STAT_WIN stStatWin;       // Statistics window configuration | [ISP_STAT_WIN]
    FH_UINT16 u16YHighThreshold;  // Upper AWB statistics threshold | [0~0xfff]
    FH_UINT16 u16YLowThreshold;   // Lower AWB statistics threshold | [0~0xfff]
    STAT_WHITE_POINT stPoint[6];  // AWB white-box points A, B, C, D, E, F: Ax=Bx By=Cy Dy=Ey Ex=Fx | [STAT_WHITE_POINT]
} ISP_AWB_STAT_CFG;

typedef struct _ISP_AWB_STAT2_S_
{
    AWB_BLOCK_STAT stBlkStat;  // AWB statistics, up to 32*32; position selectable on long frame or after merging, see block diagram | [AWB_BLOCK_STAT]
} ISP_AWB_ADV_STAT;



typedef struct _ISP_AWB_ADV_STAT_CFG_S_
{
    FH_UINT8 u08StatPosSel;       // Statistics position: 0 = long frame before merging, 1 = after merging; default 1 for linear, 0 for WDR | [0~1]
    ISP_STAT_WIN1 stStatWin;      // Statistics window configuration | [ISP_STAT_WIN1]
    FH_UINT16 u16YHighThreshold;  // Upper AWB statistics threshold | [0~0xfff]
    FH_UINT16 u16YLowThreshold;   // Lower AWB statistics threshold | [0~0xfff]
    STAT_WHITE_POINT stPoint[6];  // AWB white-box points A, B, C, D, E, F: Ax=Bx By=Cy Dy=Ey Ex=Fx | [STAT_WHITE_POINT]
} ISP_AWB_ADV_STAT_CFG;

typedef struct _ISP_AWB_FRONT_STAT_S_
{
    AWB_BLOCK_STAT stBlkStat[64];  // AWB 8*8 statistics on short frame | [AWB_BLOCK_STAT]
} ISP_AWB_FRONT_STAT;

typedef struct _ISP_HIST_STAT_S_
{
    struct _hist_bin
    {
        FH_UINT32 cnt;  // Count per bin | [0~0x7fffff]
        FH_UINT64 sum;  // Sum per bin | [0~0x3ffffffff]
    } bin[33];          // Histogram statistics containing 33 bins
} ISP_HIST_STAT;

typedef struct _ISP_HIST_STAT_CFG_S_
{
    ISP_STAT_WIN stStatWin;        // Statistics window configuration | [ISP_STAT_WIN]
    FH_UINT16 u16HistStatThr[32];  // Histogram statistics thresholds | [0x0~0xfff]
} ISP_HIST_STAT_CFG;
/**|GLOBAL_STAT|**/
typedef struct _GLOBE_STAT_S
{
    struct _Block_gstat
    {
        FH_UINT32 sum;  // Global statistics sum | [0~0xffffffff]
        FH_UINT32 cnt;  // Global statistics count | [0~0xffffffff]
        FH_UINT32 max;  // Maximum brightness in the statistics block | [0~0xffffffff]
        FH_UINT32 min;  // Minimum brightness in the statistics block | [0~0xffffffff]
    } r, gr, gb, b;
} GLOBE_STAT;

typedef struct _GLOBE_STAT_CFG_S
{
    ISP_STAT_WIN1 stStatWin;  // Statistics window configuration; for global statistics winHSize and winVSize must be less than 512, especially when using few windows | [ISP_STAT_WIN1]
    FH_UINT16 u16ChnThH;      // Upper statistics pixel threshold, default 0xfff | [0x0~0xfff]
    FH_UINT16 u16ChnThL;      // Lower statistics pixel threshold, default 0 | [0x0~0xfff]
} GLOBE_STAT_CFG;

typedef struct _DEHAZE_STAT_S
{
    FH_UINT32 u32DehazeRGB[2048];  // Atmospheric light statistics for RGB channels in 32*64 dehaze windows: B(bit20~29)|G(bit10~19)|R(bit0~9) | [0~0x3fffffff]
    FH_UINT16 u16DehazeIdx;        // Index of the window containing the maximum of the measured minima | [0~0x7ff]
} DEHAZE_STAT;

/**|FAST_BOOT|**/
/******************************************************************/
/******************isp init cfg structure**************************/
/******************************************************************/
/******************************************************************/
typedef struct _BLC_INIT_CFG_S
{
    FH_UINT16 blc_level; // Black level | [0~0xffff]
} BLC_INIT_CFG;

typedef struct _WB_INIT_CFG_S
{
    FH_UINT16 wbGain[3];  // Three-channel white balance gains: rgain, ggain, bgain | [0~0x1fff]
} WB_INIT_CFG;

typedef struct _CCM_INIT_CFG_S
{
    FH_UINT8  ccmIdx;     // Selected CCM index | [0~1]
    FH_SINT16 ccmCfg[9];  // Color correction matrix | [-4096~4095]
} CCM_INIT_CFG;

typedef struct _DPC_INIT_CFG_S
{
    FH_UINT8 ctrlMode;  // Defective-pixel correction mode | [0~3]
    FH_UINT8 str;  // Defective-pixel correction ratio threshold | [0~7]
} DPC_INIT_CFG;

typedef struct _APC_INIT_CFG_S
{
    FH_UINT8 edgeStr;  // Edge sharpening gain, corresponding to driver apc_edge_weight; low 4 bits unused, U8 | [0x0~0xff]
    FH_UINT8 detailStr;  // Detail enhancement gain, corresponding to driver apc_detail_weight; low 4 bits unused, U8 | [0x0~0xff]
    FH_UINT8 positiveStr;  // Overall positive gain, U8 | [0~0xff]
    FH_UINT8 negativeStr;  // Overall negative gain, U8 | [0~0xff]
} APC_INIT_CFG;

typedef struct _YNR_INIT_CFG_S
{
    FH_UINT8 th_str[3];  // th_str[0] high-frequency, th_str[1] mid-frequency and th_str[2] low-frequency brightness thresholds, U4.4 | [0~0xff]
} YNR_INIT_CFG;

typedef struct _CTR_INIT_CFG_S
{
    FH_UINT16 ctr;  // Contrast enhancement factor, U2.6 | [0~255]
} CTR_INIT_CFG;

typedef struct _SAT_INIT_CFG_S
{
    FH_UINT16 sat;  // Saturation adjustment factor, U3.5 | [0~0xff]
    FH_UINT16 blue_sup;  // Blue saturation component, U2.6 | [0~200]
    FH_UINT16 red_sup;  // Red saturation component, U2.6 | [0~200]
} SAT_INIT_CFG;

typedef struct _GAMMA_MODE_INIT_CFG_S
{
    FH_UINT16 gamma_mode;  // Current gamma operating mode | [0~3]
} GAMMA_MODE_INIT_CFG;

typedef struct _GAMMA_INIT_CFG_S
{
    FH_UINT32 gamma[80];  // Gamma table values | [0~0xffffffff]
} GAMMA_INIT_CFG;

typedef struct _LTM_INIT_CFG_S
{
    FH_UINT32 ltm[128]; // LTM table values | [0~0xffffffff]
} LTM_INIT_CFG;

typedef struct _ISP_GAIN_INIT_CFG_S
{
    FH_UINT32 u32IspGain; // ISP gain value [0~0xffffffff]
} ISP_GAIN_INIT_CFG;
/******************************************************************/
/******************end of isp init cfg structure*******************/
/******************************************************************/
/******************************************************************/

/******************isp sensor common_if interface******************/
typedef struct _MAP_INTT_GAIN_CFG_S
{
    FH_SINT32 currFormat;  // Current sensor format | [0~0xffffffff]
    FH_SINT32 desFormat;   // Target sensor format | [0~0xffffffff]
    FH_UINT32 currIntt;    // Current exposure time, in lines | [0~0xffffffff]
    FH_UINT32 currTotalGain; // Current exposure gain, U.6 precision | [0~0xffffffff]
    FH_UINT32 desIntt;     // Calculated exposure time, in lines | [0~0xffffffff]
    FH_UINT32 desTotalGain; // Calculated exposure gain, U.6 precision | [0~0xffffffff]
} MAP_INTT_GAIN_CFG;

typedef struct _GPIO_PARAM_CFG_S
{
    FH_BOOL gpio_enable;  // Whether to drive GPIO high or low in the second stage | [0-0x1]
    FH_UINT32 gpio_time;  // Delay for driving GPIO high or low in the second stage | [0-0xffffffff]
} GPIO_PARAM_CFG;

typedef struct _BLC_PARAM_CFG_S
{
    FH_UINT32 blc_value;  // Configured first-stage BLC value | [0~0xffff]
} BLC_PARAM_CFG;

typedef union
{
    BLC_PARAM_CFG blc_param_cfg;
    GPIO_PARAM_CFG gpio_param_cfg;
    MAP_INTT_GAIN_CFG mapInttGainCfg;
    unsigned int dw[128];
} ISP_SENSOR_COMMON_CMD_DATA0;

typedef union
{
    unsigned int dw[128];
} ISP_SENSOR_COMMON_CMD_DATA1;
/*******************************************************************/

/**|RUBBISH|**/
typedef enum _SNS_CLK_S_ {
    SNS_CLK_24_POINT_0   = 0x1,
    SNS_CLK_27_POINT_0   = 0x2,
    SNS_CLK_37_POINT_125 = 0x3,
    SNS_CLK_DUMMY =0xffffffff,
} SNS_CLK;

typedef enum _SNS_DATA_BIT_S_ {
    LINER_DATA_8_BITS  = 0x1,
    LINER_DATA_12_BITS = 0x2,
    LINER_DATA_14_BITS = 0x3,
    WDR_DATA_16_BITS   = 0x4,
    SNS_DATA_BITS_DUMMY =0xffffffff,
} SNS_DATA_BITS;

typedef enum _SIGNAL_POLARITY_S_ {
    ACTIVE_HIGH = 0x0,
    ACTIVE_LOW = 0x1,
    SIGNAL_POLARITY_DUMMY =0xffffffff,
} SIGNAL_POLARITY;

typedef struct _ISP_VI_HW_ATTR_S_
{
    SNS_CLK         eSnsClock;         // Configured CIS clock | [SNS_CLK]
    SNS_DATA_BITS   eSnsDataBits;      // Configured sensor data bit width | [SNS_DATA_BITS]
    SIGNAL_POLARITY eHorizontalSignal; // Horizontal clock polarity | [0~1]
    SIGNAL_POLARITY eVerticalSignal;   // Vertical clock polarity | [0~1]
    FH_BOOL         u08Mode16;         //  | [ ]
    FH_UINT32       u32DataMaskHigh;   //  | [ ]
    FH_UINT32       u32DataMaskLow;    //  | [ ]
} ISP_VI_HW_ATTR;

typedef struct _ISP_ALGORITHM_S_
{
    FH_UINT8 u08Name[16];    //  | [ ]
    FH_UINT8 u08AlgorithmId; //  | [ ]
    FH_VOID (*run)(FH_VOID); //  | [ ]
} ISP_ALGORITHM;

typedef struct _STATIC_DPC_CFG_S_
{
    FH_BOOL   bStaticDccEn;
    FH_BOOL   bStaticDpcEn;
    FH_UINT32 u32DpcTable[1024];
    FH_UINT16 u16DpcCol[32];
} STATIC_DPC_CFG;

typedef struct _ISP_DEBUG_INFO_S_
{
    FH_UINT32 envLuma;
    FH_UINT32 sqrtenvLuma;
    FH_UINT32 sensor_gain;
    FH_UINT32 isp_gain;
} ISP_DEBUG_INFO;

typedef struct _ISP_DEFAULT_PARAM_
{
    ISP_BLC_ATTR       stBlcCfg;     //　 | [ ]
    ISP_LTM_CFG        stLtmCfg;     //  | [ ]
    ISP_GAMMA_CFG      stGamma;      //  | [ ]
    ISP_SAT_CFG        stSaturation; //  | [ ]
    ISP_APC_CFG        stApc;        //  | [ ]
    ISP_CONTRAST_CFG   stContrast;   //  | [ ]
    ISP_BRIGHTNESS_CFG stBrt;        //  | [ ]
    ISP_NR3D_CFG       stNr3d;       //  | [ ]
    ISP_NR2D_CFG       stNr2d;       //  | [ ]
    ISP_YNR_CFG        stYnr;        //  | [ ]
    ISP_CNR_CFG        stCnr;        //  | [ ]
    DYNAMIC_DPC_CFG    stDpc;        //  | [ ]
    ISP_LSC_CFG        stLscCfg;     //  | [ ]
} ISP_DEFAULT_PARAM;

#pragma pack()
#ifdef __cplusplus
#if __cplusplus
}
#endif
#endif /* __cplusplus */

#endif /*_ISP_COMMON_H_*/
