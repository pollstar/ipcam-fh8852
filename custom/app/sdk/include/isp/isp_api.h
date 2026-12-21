#ifndef _ISP_API_H_
#define _ISP_API_H_


#include "isp_common.h"
#include "isp_sensor_if.h"

#ifdef __cplusplus
#if __cplusplus
extern "C"
{
#endif
#endif /* __cplusplus */

#define lift_shift_bit_num(bit_num)			(1<<bit_num)
// #define DEBUG_API 1

#define CHECK_VALIDATION(x, a, b)                                                                                                  \
    do                                                                                                                             \
    {                                                                                                                              \
        int r;                                                                                                                     \
        if ((x < a) || (x > b))                                                                                                    \
        {                                                                                                                          \
            if (x < a)                                                                                                             \
                r = a;                                                                                                             \
            else                                                                                                                   \
                r = b;                                                                                                             \
            fh_printf("[WARNING]parameter out of range @%s %s= %d | range=[%d,%d] | auto clip to %d\n", __func__, #x, x, a, b, r); \
            x = r;                                                                                                                 \
        }                                                                                                                          \
    } while (0)

#define TRACE_API ispTrace_FunctionName(__func__)

#define FUNC_DEP __attribute__((deprecated))

enum ISP_HW_MODULE_LIST
{
    HW_MODUL_WBS           = lift_shift_bit_num(0),
    HW_MODUL_WBL           = lift_shift_bit_num(1),
    HW_MODUL_WDR           = lift_shift_bit_num(2),
    HW_MODUL_HMIRROR       = lift_shift_bit_num(3),
    HW_MODUL_LSC           = lift_shift_bit_num(4),

    HW_MODUL_DPC           = lift_shift_bit_num(5),
    HW_MODUL_GB            = lift_shift_bit_num(6),
    HW_MODUL_STAT_AF       = lift_shift_bit_num(7),
    HW_MODUL_GAIN          = lift_shift_bit_num(8),

    HW_MODUL_POST_GAIN     = lift_shift_bit_num(9),
    HW_MODUL_STAT_HIST     = lift_shift_bit_num(10),
    HW_MODUL_GLOBE_STAT    = lift_shift_bit_num(11),
    HW_MODUL_WB            = lift_shift_bit_num(12),
    HW_MODUL_FCCFA         = lift_shift_bit_num(13),
    HW_MODUL_HLR           = lift_shift_bit_num(14),
    HW_MODUL_RGBB          = lift_shift_bit_num(15),
    HW_MODUL_LTM           = lift_shift_bit_num(16),
    HW_MODUL_RGBB2         = lift_shift_bit_num(17),
    HW_MODUL_CGAMMA        = lift_shift_bit_num(18),
    HW_MODUL_YGAMMA        = lift_shift_bit_num(19),
    HW_MODUL_YNR           = lift_shift_bit_num(20),
    HW_MODUL_CNR           = lift_shift_bit_num(21),
    HW_MODUL_APC           = lift_shift_bit_num(22),
    HW_MODUL_PURPLE        = lift_shift_bit_num(23),
    HW_MODUL_CHROMA        = lift_shift_bit_num(24),
    HW_MODUL_LOCAL_CHROMA  = lift_shift_bit_num(25),
    HW_MODUL_YIE           = lift_shift_bit_num(26),
    HW_MODUL_CIE           = lift_shift_bit_num(27),
    HW_MODUL_DEHAZE        = lift_shift_bit_num(28),

    HW_MODUL_NR3D          = lift_shift_bit_num(29),
    HW_MODUL_LCE           = lift_shift_bit_num(30),
    HW_MODUL_NR2D          = lift_shift_bit_num(31),
    ISP_HW_MODULE_LIST_DUMMY=0xffffffff,
};

/**SYSTEM_CONTROL*/

/*
*   Name: API_ISP_GetBuffSize
*            Get the size of the buffer allocated in the ISP.
*
*   Parameters:
*
*       [IN] FH_UINT32 width
*            Input frame width.
*
*       [IN]  FH_UINT32 height
*            Input frame height.
*
*   Return:
*            Size of the buffer allocated in the ISP.
*   Note:
*       Call only when calculating memory usage; do not call during normal ISP operation or an exception will occur.
*/
FH_SINT32 API_ISP_GetBuffSize(FH_UINT32 width, FH_UINT32 height);
/*
*   Name: API_ISP_MemInit
*            Allocate and initialize memory used internally by the ISP.
*
*   Parameters:
*
*       [IN]  FH_UINT32 width
*            Width of the frame processed by the ISP.
*
*       [IN]  FH_UINT32 height
*            Height of the frame processed by the ISP.
*
*   Return:
*            0 (success)
*           -1 (failed to open the ISP device driver)
*   Note:
*       None
*/
FH_SINT32 API_ISP_MemInit( FH_UINT32 width, FH_UINT32 height );
/*
*   Name: API_ISP_GetBinAddr
*            Get the address and size of the ISP parameter data.
*
*   Parameters:
*
*       [OUT] FH_UINT32 *u32BinAddr
*            Parameter data address.
*
*       [OUT] FH_UINT32 *u32BinSize
*            Parameter data size.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetBinAddr(FH_UINT32 *u32BinAddr,FH_UINT32 *u32BinSize);
/*
*   Name: API_ISP_SetViHwAttr
*            Deprecated.
*
*   Parameters:
*
*       [IN] const ISP_VI_HW_ATTR *pstViHwAttr
*            Input VI configuration information.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_SetViHwAttr(const ISP_VI_HW_ATTR *pstViHwAttr);
/*
*   Name: API_ISP_SetCisClk
*            Configure the clock supplied to the sensor.
*
*   Parameters:
*
*       [IN] FH_UINT32 cisClk
*            Clock frequency to configure.
*
*   Return:
*            Returns 0 on success or ERROR_ISP_SET_CIS_CLK on error.
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCisClk(FH_UINT32 cisClk);
/*
*   Name: API_ISP_CisClkEn
*            Enable or disable the clock supplied to the sensor.
*
*   Parameters:
*
*       [IN] FH_BOOL bEn
*            1 enables the clock; 0 disables it.
*
*   Return:
*            0 (success), or ERROR_ISP_SET_CIS_CLK on error
*   Note:
*       None
*/
FH_SINT32 API_ISP_CisClkEn(FH_BOOL bEn);
/*
*   Name: API_ISP_SetViAttr
*            Configure VI frame dimensions.
*
*   Parameters:
*
*       [IN] const ISP_VI_ATTR_S *pstViAttr
*            Pointer to an ISP_VI_ATTR_S structure.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetViAttr(const ISP_VI_ATTR_S *pstViAttr);
/*
*   Name: API_ISP_GetViAttr
*            Get current frame dimension information.
*
*   Parameters:
*
*       [OUT] ISP_VI_ATTR_S *pstViAttr
*            Pointer to an ISP_VI_ATTR_S structure.
*
*   Return:
*            0 (success),
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetViAttr(ISP_VI_ATTR_S *pstViAttr);
/*
*   Name: API_ISP_GetIspMode
*            Deprecated.
*
*   Parameters:
*
*       [OUT] FH_UINT32 *mode
*            Current ISP operating mode (pass-through/non-pass-through).
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_GetIspMode(FH_UINT32 *mode);
/*
*   Name: API_ISP_Init
*            Initialize ISP hardware registers and start the ISP.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success)
*        -1003 (ISP initialization error)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Init(FH_VOID);

FH_SINT32 FUNC_DEP API_ISP_SetIspParam(ISP_DEFAULT_PARAM *pstDefaultParam);
/*
*   Name: API_ISP_LoadIspParam
*            Load the specified parameters into driver registers.
*
*   Parameters:
*
*       [IN] char *isp_param_buff
*            Pointer to the specified parameters.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_LoadIspParam(char *isp_param_buff);
/*
*   Name: API_ISP_CLEAN_CIRCLUAR_BUFF
*            Clear the circular buffer.
*
*   Parameters:
*
*            None
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_CLEAN_CIRCLUAR_BUFF(FH_VOID);
/*
*   Name: API_ISP_Pause
*            Pause ISP image processing and output.
*
*   Parameters:
*
*            None
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Pause(FH_VOID);
/*
*   Name: API_ISP_SoftReset
*            Soft-reset the ISP.
*
*   Parameters:
*
*            None
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SoftReset(FH_VOID);
FH_SINT32 FUNC_DEP API_ISP_KickStart(FH_VOID);
/*
*   Name: API_ISP_Resume
*            Resume ISP image processing and output.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Resume(FH_VOID);
/*
*   Name: API_ISP_DetectPicSize
*            Check whether frame dimensions match expectations.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success), or ERROR_ISP_DETECT_NO_INPUT or ERROR_ISP_UNEXPECTED_PIC_SIZE on error
*   Note:
*       None
*/
FH_SINT32 API_ISP_DetectPicSize(FH_VOID);
/*
*   Name: API_ISP_Run
*            Run ISP strategies.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success),
*           -1 (image lost)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Run(FH_VOID);
/*
*   Name: API_ISP_AE_AWB_Run
*            Run ISP AE and AWB strategies.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success)
*            Image lost (ERROR_ISP_WAIT_PICEND_FAILED)
*   Note:
*       None
*/
FH_SINT32 API_ISP_AE_AWB_Run(FH_VOID);
/*
*   Name: API_ISP_Exit
*            Exit the ISP thread and clean up its state.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Exit(FH_VOID);
/*
*   Name: API_ISP_SensorRegCb
*            Copy the sensor callbacks to the destination address.
*
*   Parameters:
*
*       [IN] FH_UINT32 u32SensorId
*            Unused.
*
*       [IN]  struct isp_sensor_if* pstSensorFunc
*            Pointer to a isp_sensor_if structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SensorRegCb(FH_UINT32 u32SensorId, struct isp_sensor_if* pstSensorFunc);
/*
*   Name: API_ISP_SensorUnRegCb
*            Unregister the sensor callbacks registered with the ISP.
*
*   Parameters:
*
*       [IN] FH_UINT32 u32SensorId
*            Unused.
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SensorUnRegCb(FH_UINT32 u32SensorId);
/*
*   Name: API_ISP_Set_HWmodule_cfg
*            Configure the hardware enable state of ISP modules.
*
*   Parameters:
*
*       [IN] const FH_UINT32 u32modulecfg
*            Each bit is a hardware enable bit: 0 = off, 1 = on. See ISP_HW_MODULE_LIST.
*
*   Return:
*            0 (success)
*   Note:
*       Use this function to switch multiple modules at once; use API_ISP_Set_Determined_HWmodule to control a single module.
*/
FH_SINT32 API_ISP_Set_HWmodule_cfg(const FH_UINT32 u32modulecfg);
/*
*   Name: API_ISP_Get_HWmodule_cfg
*            Get the current hardware state of ISP modules.
*
*   Parameters:
*
*       [OUT] FH_UINT32 *u32modulecfg
*            Each bit is a hardware enable bit: 0 = off, 1 = on. See ISP_HW_MODULE_LIST.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Get_HWmodule_cfg(FH_UINT32 *u32modulecfg);
/*
*   Name: API_ISP_Set_Determined_HWmodule
*            Configure the hardware enable state of an ISP module.
*
*   Parameters:
*
*       [IN] const HW_MODULE_CFG *pstModuleCfg
*            Pass the module enum value and enable state; see HW_MODULE_CFG.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       Pass only one module at a time, otherwise an error occurs.
*/
FH_SINT32 API_ISP_Set_Determined_HWmodule(const HW_MODULE_CFG *pstModuleCfg);
/*
*   Name: API_ISP_Get_Determined_HWmodule
*           Get the hardware enable state of an ISP module.
*
*   Parameters:
*
*       [INOUT] HW_MODULE_CFG *pstModuleCfg
*            Pass the module enum value to get its enable state; see HW_MODULE_CFG.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       Pass only one module at a time, otherwise an error occurs.
*/
FH_SINT32 API_ISP_Get_Determined_HWmodule(HW_MODULE_CFG *pstModuleCfg);
/*
*   Name: API_ISP_GetAlgCtrl
*            Get the software control switch register state.
*
*   Parameters:
*
*       [OUT] FH_UINT32 *u32AlgCtrl
*            Each bit is a software enable bit: 0 = off, 1 = on.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAlgCtrl(FH_UINT32 *u32AlgCtrl);
/*
*   Name: API_ISP_SetAlgCtrl
*            Set the software control switch register state.
*
*   Parameters:
*
*       [IN] FH_UINT32 u32AlgCtrl
*            Each bit is a software enable bit: 0 = off, 1 = on.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAlgCtrl(FH_UINT32 u32AlgCtrl);
/*
*   Name: API_ISP_WaitVD
*            Get the ISPF interrupt.
*
*   Parameters:
*
*       [IN] VOID
*
*   Return:
*            Any value (time at which the interrupt signal was received)
*            0 (no interrupt signal received)
*   Note:
*       None
*/
FH_SINT32 API_ISP_WaitVD(FH_VOID);
FH_SINT32 FUNC_DEP API_ISP_GetVersion(ISP_VERSION *pstIspVersion);
FH_SINT32 FUNC_DEP API_ISP_SetIspReg(FH_UINT32 u32RegAddr,FH_UINT32 u32RegData);
FH_SINT32 FUNC_DEP API_ISP_GetIspReg(FH_UINT32 u32RegAddr,FH_UINT32 *u32RegData);
/*
*   Name: API_ISP_GetRawSize
*            Get the raw data size for application-level allocation.
*
*   Parameters:
*       [OUT]  FH_UINT32* raw_size
*            Raw data size in bytes.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       Use with API_ISP_GetRaw.
*/
FH_SINT32 API_ISP_GetRawSize(FH_UINT32 *raw_size);
/*
*   Name: API_ISP_GetRaw
*            Get raw data at the ISP NR3D stage.
*
*   Parameters:
*
*       [IN] FH_BOOL strategy_en
*            Disable (0) or enable (1) hardware modules affecting image quality.
*
*       [OUT]  FH_VOID* pRawBuff
*            Address at which to store raw data.
*
*       [IN]  FH_UINT32 u32Size
*            Size of the raw data buffer.
*
*       [IN]  FH_UINT32 u32FrameCnt
*            Number of frames to export; exported frames are not consecutive.
*
*       [IN]  FRAME_TYPE type
*            Frame type.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetRaw(FH_BOOL strategy_en, FH_VOID* pRawBuff, FH_UINT32 u32Size, FH_UINT32 u32FrameCnt, FRAME_TYPE type);
/*
*   Name: API_ISP_SetRawBuf
*            Configure continuous export of multiple raw frames.
*
*   Parameters:
*
*       [IN] FH_BOOL strategy_en
*            Disable (0) or enable (1) hardware modules affecting image quality.
*
*       [IN]  ISP_RAW_BUF *raw_buf
*            Pointer to a ISP_RAW_BUF structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       The application must allocate sufficient VMM memory.
*/
FH_SINT32 API_ISP_SetRawBuf(FH_BOOL strategy_en, ISP_RAW_BUF *raw_buf);
FH_SINT32 FUNC_DEP API_ISP_CheckStatReady(FH_BOOL *isReady);
/*
*   Name: API_ISP_SetViGenCfg
*            Produce an image by feeding data through VI GEN.
*
*   Parameters:
*
*       [IN] ISP_VIGEN_CFG *vi_gen
*            Pointer to a ISP_VIGEN_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*        -3002 (null pointer error)
*   Note:
*      None
*/
FH_SINT32 API_ISP_SetViGenCfg(ISP_VIGEN_CFG *vi_gen);
/**SENSOR_CONTROL*/

/*
*   Name: API_ISP_SensorInit
*            Preinitialize the sensor without configuring its registers.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SensorInit(FH_VOID);
/*
*   Name: API_ISP_SetSensorFmt
*            Initialize the sensor.
*
*   Parameters:
*
*       [IN] FH_UINT32 format
*            Pass a FORMAT enum value to select the frame dimensions.
*
*   Return:
*            0 (success)
*        -3002 (sensor initialization error)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSensorFmt(FH_UINT32 format);

/*
*   Name: API_ISP_SensorKick
*            Start sensor output; required by some sensors.
*
*   Parameters:
*
*            None
*
*   Return:
*            0 (success)
*           -1 (sensor callbacks have not been registered)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SensorKick(FH_VOID);
/*
*   Name: API_ISP_SetSensorIntt
*            Configure the sensor exposure value.
*
*   Parameters:
*
*       [IN] FH_UINT32 intt
*            Exposure value to set.
*
*   Return:
*            0 (success)
*           -1 (sensor callbacks have not been registered).
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSensorIntt(FH_UINT32 intt);
/*
*   Name: API_ISP_SetSensorGain
*            Configure the sensor gain.
*
*   Parameters:
*
*       [IN] FH_UINT32 gain
*            Gain value.
*
*   Return:
*            0 (success)
*           -1 (sensor callbacks have not been registered)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSensorGain(FH_UINT32 gain);
/*
*   Name: API_ISP_MapInttGain
*            When switching frame formats, convert the current format's exposure and gain values to those of the target format.
*
*   Parameters:
*
*       [IN] ISP_SENSOR_COMMON_CMD_DATA0 *pstMapInttGainCfg
*            Pointer to a ISP_SENSOR_COMMON_CMD_DATA0 structure; see its definition for member details.
*
*   Return:
*            0 (success)
*           -1 (sensor callbacks have not been registered)
*   Note:
*       None
*/
FH_SINT32 API_ISP_MapInttGain(ISP_SENSOR_COMMON_CMD_DATA0 *pstMapInttGainCfg);
/*
*   Name: API_ISP_SetSensorReg
*            Configure a sensor register.
*
*   Parameters:
*
*       [IN] FH_UINT16 addr
*            Sensor register address.
*
*       [IN] FH_UINT16 data
*            Value to configure.
*
*   Return:
*            0 (success)
*           -1 (sensor callbacks have not been registered)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSensorReg(FH_UINT16 addr,FH_UINT16 data);
/*
*   Name: API_ISP_GetSensorReg
*            Read a sensor register.
*
*   Parameters:
*
*       [IN] FH_UINT16 addr
*            Sensor register address.
*
*       [OUT]  FH_UINT16 *data
*            Value read.
*
*   Return:
*            0 (success)
*           -1 (sensor callbacks have not been registered)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetSensorReg(FH_UINT16 addr, FH_UINT16 *data);

/** AE **/
/*
*   Name: API_ISP_SetAeDefaultCfg
*            Set AE parameters.
*
*   Parameters:
*
*       [IN] AE_DEFAULT_CFG *pstAeDefaultCfg
*            Pointer to a AE_DEFAULT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAeDefaultCfg(AE_DEFAULT_CFG *pstAeDefaultCfg);
/*
*   Name: API_ISP_GetAeDefaultCfg
*            Get AE parameters.
*
*   Parameters:
*
*       [OUT] AE_DEFAULT_CFG *pstAeDefaultCfg
*            Pointer to a AE_DEFAULT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAeDefaultCfg(AE_DEFAULT_CFG *pstAeDefaultCfg);
/*
*   Name: API_ISP_SetAeRouteCfg
*            Set AE route mode parameters.
*
*   Parameters:
*
*       [IN] AE_ROUTE_CFG *pstAeRouteCfg
*            Pointer to a AE_ROUTE_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAeRouteCfg(AE_ROUTE_CFG *pstAeRouteCfg);
/*
*   Name: API_ISP_GetAeRouteCfg
*            Get AE route mode parameters.
*
*   Parameters:
*
*       [OUT] AE_ROUTE_CFG *pstAeRouteCfg
*            Pointer to a AE_ROUTE_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAeRouteCfg(AE_ROUTE_CFG *pstAeRouteCfg);
/*
*   Name: API_ISP_SetAeInfo
*            Set AE exposure time and gain in the sensor and hardware registers.
*
*   Parameters:
*
*       [IN] const ISP_AE_INFO *pstAeInfo
*            Pointer to a ISP_AE_INFO structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAeInfo(const ISP_AE_INFO *pstAeInfo);
/*
*   Name: API_ISP_GetAeInfo
*           Get AE exposure time and gain from the sensor and hardware registers.
*
*   Parameters:
*
*       [OUT] ISP_AE_INFO *pstAeInfo
*            Pointer to a ISP_AE_INFO structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAeInfo(ISP_AE_INFO *pstAeInfo);
/*
*   Name: API_ISP_SetAeInfo2
*            Set AE exposure time and gain in the sensor and hardware registers.
*
*   Parameters:
*
*       [IN] const ISP_AE_INFO_2 *pstAeInfo2
*            Pointer to a ISP_AE_INFO_2 structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       Unlike API_ISP_SetAeInfo, configures ISP gain as separate pre- and post-gain values.
*/
FH_SINT32 API_ISP_SetAeInfo2(const ISP_AE_INFO_2 *pstAeInfo2);
/*
*   Name: API_ISP_GetAeInfo2
*           Get AE exposure time and gain from the sensor and hardware registers.
*
*   Parameters:
*
*       [OUT] ISP_AE_INFO_2 *pstAeInfo2
*            Pointer to a ISP_AE_INFO_2 structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       Unlike API_ISPGetAeInfo, retrieves ISP gain as separate pre- and post-gain values.
*/
FH_SINT32 API_ISP_GetAeInfo2(ISP_AE_INFO_2 *pstAeInfo2);
/*
*   Name: API_ISP_GetAeStatus
*            Get AE status.
*
*   Parameters:
*
*       [OUT] ISP_AE_STATUS *pstAeStatus
*            Pointer to a ISP_AE_STATUS structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAeStatus(ISP_AE_STATUS *pstAeStatus);
/*
*   Name: API_ISP_SetAeUserStatus
*            Set user AE status.
*
*   Parameters:
*
*       [IN] AE_USER_STATUS *pstAeUserStatus
*            Pointer to a AE_USER_STATUS structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       A custom AE strategy must call this function to provide AE status to other ISP strategies; otherwise those strategies may malfunction.
*/
FH_SINT32 API_ISP_SetAeUserStatus(AE_USER_STATUS *pstAeUserStatus);

/** AWB **/
/*
*   Name: API_ISP_SetAwbDefaultCfg
*            Set AWB parameters.
*
*   Parameters:
*
*       [IN] AWB_DEFAULT_CFG *pstAwbDefaultCfg
*            Pointer to a AWB_DEFAULT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAwbDefaultCfg(AWB_DEFAULT_CFG *pstAwbDefaultCfg);
/*
*   Name: API_ISP_GetAwbDefaultCfg
*            Get AWB parameters.
*
*   Parameters:
*
*       [OUT] AWB_DEFAULT_CFG *pstAwbDefaultCfg
*            Pointer to a AWB_DEFAULT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAwbDefaultCfg(AWB_DEFAULT_CFG *pstAwbDefaultCfg);
/*
*   Name: API_ISP_GetAwbStatus
*            Get AWB status.
*
*   Parameters:
*
*       [OUT] ISP_AWB_STATUS *pstAwbStatus
*            Pointer to a ISP_AWB_STATUS structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAwbStatus(ISP_AWB_STATUS *pstAwbStatus);
/*
*   Name: API_ISP_SetAwbGain
*            Set AWB gain in hardware registers.
*
*   Parameters:
*
*       [IN] ISP_AWB_GAIN *pstAwbGain
*            Pointer to a ISP_AWB_GAIN structure; see its definition for member details.
*
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAwbGain(const ISP_AWB_GAIN *pstAwbGain);
/*
*   Name: API_ISP_GetAwbGain
*            Get AWB gain from hardware registers.
*
*   Parameters:
*
*       [OUT] const ISP_AWB_GAIN *pstAwbGain
*            Pointer to a ISP_AWB_GAIN structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)

*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAwbGain(ISP_AWB_GAIN *pstAwbGain);

/**  AF*/
FH_SINT32 FUNC_DEP API_ISP_AFlibRegCb(FH_VOID);
FH_SINT32 FUNC_DEP API_ISP_AFlibUnRegCb(FH_VOID);

/*
*   Name: API_ISP_AFAlgEn
*            Set/get the AF enable switch.
*
*   Parameters:
*
*       [IN] FH_BOOL bEn
*          Enable (bEn=1), disable (bEn=0).
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_AFAlgEn(FH_BOOL bEn);

FH_SINT32 FUNC_DEP API_ISP_AFSendCmd(FH_UINT32 u32Dev,FH_UINT32 u32Cmd,FH_VOID *param);
/*
*   Name: API_ISP_SetAFFilter
*            Set filter parameters.
*
*   Parameters:
*
*       [IN] ISP_AF_FILTER *pstAfFilter
*            Pointer to a ISP_AF_FILTER structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAFFilter(ISP_AF_FILTER *pstAfFilter);
/*
*   Name: API_ISP_GetAFFilter
*            Get filter parameters.
*
*   Parameters:
*
*       [OUT] ISP_AF_FILTER *pstAfFilter
*            Pointer to a ISP_AF_FILTER structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAFFilter(ISP_AF_FILTER *pstAfFilter);
FH_SINT32 FUNC_DEP API_ISP_SetAFStatAddr(const ISP_AF_STAT_ADDR *pstAfStatAddr);
FH_SINT32 FUNC_DEP API_ISP_GetAFStatAddr(ISP_AF_STAT_ADDR *pstAfStatAddr);

/**LTM*/
/*
*   Name: API_ISP_SetLtmCfg
*            Configure LTM driver registers.
*
*   Parameters:
*
*       [IN] ISP_LTM_CFG *pstLtmCfg
*            Pointer to a ISP_LTM_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetLtmCfg(ISP_LTM_CFG *pstLtmCfg);
/*
*   Name: API_ISP_GetLtmCfg
*            Get the current LTM configuration from the driver.
*
*   Parameters:
*
*       [OUT] ISP_LTM_CFG *pstLtmCfg
*            Pointer to a ISP_LTM_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetLtmCfg(ISP_LTM_CFG *pstLtmCfg);
/**BLC*/
/*
*   Name: API_ISP_SetBlcAttr
*            Configure BLC driver registers.
*
*   Parameters:
*
*       [IN] ISP_BLC_ATTR * pstBlcAttr
*            Pointer to a ISP_BLC_ATTR structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetBlcAttr(ISP_BLC_ATTR * pstBlcAttr);
/*
*   Name: API_ISP_GetBlcAttr
*            Get the current BLC driver register values.
*
*   Parameters:
*
*       [OUT] ISP_BLC_ATTR * pstBlcAttr
*            Pointer to a ISP_BLC_ATTR structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetBlcAttr(ISP_BLC_ATTR * pstBlcAttr);

/** GB*/
/*
*   Name: API_ISP_SetGbCfg
*            Configure GB driver registers.
*
*   Parameters:
*
*       [IN] ISP_GB_CFG *pstGbCfg
*            Pointer to a ISP_GB_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetGbCfg(ISP_GB_CFG *pstGbCfg);
/*
*   Name: API_ISP_GetGbCfg
*            Get the current GB driver register values.
*
*   Parameters:
*
*       [OUT] ISP_GB_CFG *pstGbCfg
*            Pointer to a ISP_GB_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetGbCfg(ISP_GB_CFG *pstGbCfg);
/** DPC*/

FH_SINT32 FUNC_DEP API_ISP_SetStaticDpc(STATIC_DPC_CFG *pstStaticDpc);
FH_SINT32 FUNC_DEP API_ISP_GetStaticDpc(STATIC_DPC_CFG *pstStaticDpc);
/*
*   Name: API_ISP_SetDynamicDpc
*            Configure dynamic DPC driver registers.
*
*   Parameters:
*
*       [IN] DYNAMIC_DPC_CFG *pstDynamicDpc
*            Pointer to a DYNAMIC_DPC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetDynamicDpc(DYNAMIC_DPC_CFG *pstDynamicDpc);
/*
*   Name: API_ISP_GetDynamicDpc
*            Get the current dynamic DPC driver register values.
*
*   Parameters:
*
*       [OUT] DYNAMIC_DPC_CFG *pstDynamicDpc
*            Pointer to a DYNAMIC_DPC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetDynamicDpc(DYNAMIC_DPC_CFG *pstDynamicDpc);
/** LSC*/
/*
*   Name: API_ISP_SetLscCfg
*            Configure LSC parameters.
*
*   Parameters:
*
*       [IN] ISP_LSC_CFG *pstLscCfg
*            Pointer to a ISP_LSC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetLscCfg(ISP_LSC_CFG *pstLscCfg);
/** NR3D*/
/*
*   Name: API_ISP_SetNr3dCfg
*            Configure NR3D driver registers.
*
*   Parameters:
*
*       [IN] ISP_NR3D_CFG *pstNr3dCfg
*            Pointer to a ISP_NR3D_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetNr3dCfg(ISP_NR3D_CFG *pstNr3dCfg);
/*
*   Name: API_ISP_GetNR3DCfg
*            Get the current NR3D driver register values.
*
*   Parameters:
*
*       [OUT] ISP_NR3D_CFG *pstNr3dCfg
*            Pointer to a ISP_NR3D_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetNr3dCfg(ISP_NR3D_CFG *pstNr3dCfg);
/*
*   Name: API_ISP_SetNR3DCoeffCfg
*            Configure the NR3D coeff curve using four coordinate pairs.
*
*   Parameters:
*
*       [IN] const ISP_NR3D_COEFF_CFG *pstNr3dCoeffCfg
*            Pointer to a ISP_NR3D_COEFF_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetNr3dCoeffCfg(ISP_NR3D_COEFF_CFG *pstNr3dCoeffCfg);
/** NR2D*/
/*
*   Name: API_ISP_SetNR2DCfg
*            Configure NR2D driver registers.
*
*   Parameters:
*
*       [IN] ISP_NR2D_CFG *pstNr2dCfg
*            Pointer to a ISP_NR2D_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetNR2DCfg(ISP_NR2D_CFG *pstNr2dCfg);
/*
*   Name: API_ISP_GetNR2DCfg
*            Get the current NR2D driver register values.
*
*   Parameters:
*
*       [OUT] ISP_NR2D_CFG *pstNr2dCfg
*            Pointer to a ISP_NR2D_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetNR2DCfg(ISP_NR2D_CFG *pstNr2dCfg);

/**HLR*/
/*
*   Name: API_ISP_SetHlrCfg
*            Configure HLR driver registers.
*
*   Parameters:
*
*       [IN] ISP_HLR_CFG *pstHlrCfg
*            Pointer to a ISP_HLR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetHlrCfg(ISP_HLR_CFG *pstHlrCfg);
/*
*   Name: API_ISP_GetHlrCfg
*            Get the current HLR driver register values.
*
*   Parameters:
*
*       [OUT] ISP_HLR_CFG *pstHlrCfg
*            Pointer to a ISP_HLR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetHlrCfg(ISP_HLR_CFG *pstHlrCfg);
/**IE*/
/*
*   Name: API_ISP_SetContrastCfg
*            Configure contrast-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_CONTRAST_CFG *pstContrastCfg
*            Pointer to a ISP_CONTRAST_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetContrastCfg(ISP_CONTRAST_CFG *pstContrastCfg);
/*
*   Name: API_ISP_GetContrastCfg
*            Get the current contrast-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_CONTRAST_CFG *pstContrastCfg
*            Pointer to a ISP_CONTRAST_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetContrastCfg(ISP_CONTRAST_CFG *pstContrastCfg);
/*
*   Name: API_ISP_SetBrightnessCfg
*            Configure brightness-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_BRIGHTNESS_CFG *pstBrightnessCfg
*            Pointer to a ISP_BRIGHTNESS_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetBrightnessCfg(ISP_BRIGHTNESS_CFG *pstBrightnessCfg);
/*
*   Name: API_ISP_GetBrightnessCfg
*            Get the current brightness-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_BRIGHTNESS_CFG *pstBrightnessCfg
*            Pointer to a ISP_BRIGHTNESS_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetBrightnessCfg(ISP_BRIGHTNESS_CFG *pstBrightnessCfg);
/**CE*/
/*
*   Name: API_ISP_SetSaturation
*            Configure contrast-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_SAT_CFG *pstCeCfg
*            Pointer to a ISP_SAT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSaturation(ISP_SAT_CFG *pstCeCfg);
/*
*   Name: API_ISP_GetSaturation
*            Get the current contrast-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_SAT_CFG *pstCeCfg
*            Pointer to a ISP_SAT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetSaturation(ISP_SAT_CFG *pstCeCfg);
/**APC*/
/*
*   Name: API_ISP_SetApcCfg
*            Configure sharpness-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_APC_CFG *pstApcCfg
*            Pointer to a ISP_APC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetApcCfg(ISP_APC_CFG *pstApcCfg);
/*
*   Name: API_ISP_GetApcCfg
*            Get the current sharpness-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_APC_CFG *pstApcCfg
*            Pointer to a ISP_APC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetApcCfg(ISP_APC_CFG *pstApcCfg);
/*
*   Name: API_ISP_SetApcMtCfg
*            Configure APC and NR3D linkage parameters.
*
*   Parameters:
*
*       [IN] ISP_APC_MT_CFG *pstApcMtCfg
*            Pointer to a ISP_APC_MT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetApcMtCfg(ISP_APC_MT_CFG *pstApcMtCfg);
/*
*   Name: API_ISP_GetApcMtCfg
*            Get APC and NR3D linkage parameters.
*
*   Parameters:
*
*       [OUT] ISP_APC_MT_CFG *pstApcMtCfg
*             Pointer to a ISP_APC_MT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetApcMtCfg(ISP_APC_MT_CFG *pstApcMtCfg);
/**GAMMA*/
/*
*   Name: API_ISP_SetGammaCfg
*            Configure gamma-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_GAMMA_CFG *pstGammaCfg
*            Pointer to a ISP_GAMMA_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetGammaCfg(ISP_GAMMA_CFG *pstGammaCfg);
/*
*   Name: API_ISP_GetGammaCfg
*            Get the current gamma-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_GAMMA_CFG *pstGammaCfg
*            Pointer to a ISP_GAMMA_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetGammaCfg(ISP_GAMMA_CFG *pstGammaCfg);

/**YCNR*/
/*
*   Name: API_ISP_SetYnrCfg
*            Configure YNR-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_YNR_CFG *pstYnrCfg
*            Pointer to a ISP_YNR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetYnrCfg(ISP_YNR_CFG *pstYnrCfg);
/*
*   Name: API_ISP_GetYnrCfg
*            Get the current YNR-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_YNR_CFG *pstYnrCfg
*            Pointer to a ISP_YNR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetYnrCfg(ISP_YNR_CFG *pstYnrCfg);
/*
*   Name: API_ISP_SetYnrMtCfg
*            Configure YNR and NR3D linkage parameters.
*
*   Parameters:
*
*       [IN] ISP_YNR_MT_CFG *pstYnrMtCfg
*             Pointer to a ISP_YNR_MT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetYnrMtCfg(ISP_YNR_MT_CFG *pstYnrMtCfg);
/*
*   Name: API_ISP_GetYnrMtCfg
*           Get YNR and NR3D linkage parameters.
*
*   Parameters:
*
*       [OUT] ISP_YNR_MT_CFG *pstYnrMtCfg
*             Pointer to a ISP_YNR_MT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetYnrMtCfg(ISP_YNR_MT_CFG *pstYnrMtCfg);
/*
*   Name: API_ISP_SetCnrCfg
*            Configure CNR-related driver registers.
*
*   Parameters:
*
*       [IN] ISP_CNR_CFG *pstCnrCfg
*            Pointer to a ISP_CNR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCnrCfg(ISP_CNR_CFG *pstCnrCfg);
/*
*   Name: API_ISP_GetCnrCfg
*            Get the current CNR-related driver register values.
*
*   Parameters:
*
*       [OUT] ISP_CNR_CFG *pstCnrCfg
*            Pointer to a ISP_CNR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetCnrCfg(ISP_CNR_CFG *pstCnrCfg);
/*
*   Name: API_ISP_SetCnrMtCfg
*           Set CNR and NR3D linkage parameters.
*
*   Parameters:
*
*       [IN] ISP_CNR_MT_CFG *pstCnrMtCfg
*             Pointer to a ISP_CNR_MT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCnrMtCfg(ISP_CNR_MT_CFG *pstCnrMtCfg);
/*
*   Name: API_ISP_GetCnrMtCfg
*           Get CNR and NR3D linkage parameters.
*
*   Parameters:
*
*       [OUT] ISP_CNR_MT_CFG *pstCnrMtCfg
*             Pointer to a ISP_CNR_MT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetCnrMtCfg(ISP_CNR_MT_CFG *pstCnrMtCfg);
/**PURPLE*/
/*
*   Name: API_ISP_SetAntiPurpleBoundary
*            Configure purple-fringe correction driver registers.
*
*   Parameters:
*
*       [IN] ISP_PURPLEFRI_CFG *pstPurplefriCfg
*            Pointer to a ISP_PURPLEFRI_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAntiPurpleBoundary(ISP_PURPLEFRI_CFG *pstPurplefriCfg);
/*
*   Name: API_ISP_GetAntiPurpleBoundary
*            Get the current purple-fringe correction driver register values.
*
*   Parameters:
*
*       [OUT] ISP_PURPLEFRI_CFG *pstPurplefriCfg
*            Pointer to a ISP_PURPLEFRI_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAntiPurpleBoundary(ISP_PURPLEFRI_CFG *pstPurplefriCfg);

/**LC*/
/*
*   Name: API_ISP_SetLcCfg
*            Configure local chroma driver registers.
*
*   Parameters:
*
*       [IN] ISP_LC_CFG *pstLCCfg
*            Pointer to a ISP_LC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetLcCfg(ISP_LC_CFG *pstLCCfg);
/*
*   Name: API_ISP_GetLcCfg
*            Get the current local chroma driver register values.
*
*   Parameters:
*
*       [OUT] ISP_LC_CFG *pstLCCfg
*            Pointer to a ISP_LC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetLcCfg(ISP_LC_CFG *pstLCCfg);

/**Debug Interface**/
/*
*   Name: API_ISP_ReadMallocedMem
*            Read a value at a specified offset in VMM-allocated memory.
*
*   Parameters:
*
*       [IN] FH_SINT32 intMemSlot
*            Allocated memory type, which determines the base address.
*
*       [IN]  FH_UINT32 offset
*            Offset from the base address of the selected memory.
*
*       [OUT]  FH_UINT32 *pstData
*            Address at which to store the value read.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_ReadMallocedMem(FH_SINT32 intMemSlot, FH_UINT32 offset, FH_UINT32 *pstData);
/*
*   Name: API_ISP_WriteMallocedMem
*            Write a value at a specified offset in VMM-allocated memory.
*
*   Parameters:
*
*       [IN] FH_SINT32 intMemSlot
*            Allocated memory type, which determines the base address.
*
*       [IN]  FH_UINT32 offset
*            Offset from the base address of the selected memory.
*
*       [IN]  FH_UINT32 *pstData
*            Value to write to the destination address.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_WriteMallocedMem(FH_SINT32 intMemSlot, FH_UINT32 offset, FH_UINT32 *pstData);
/*
*   Name: API_ISP_ImportMallocedMem
*            Import data of a specified size at a specified offset in VMM-allocated memory.
*
*   Parameters:
*
*       [IN] FH_SINT32 intMemSlot
*            Allocated memory type, which determines the base address.
*
*       [IN]  FH_UINT32 offset
*            Offset from the base address of the selected memory.
*
*       [IN]  FH_UINT32 *pstSrc
*            Starting address of the data to import.
*
*       [IN]  FH_UINT32 size
*            Size of the data to import.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_ImportMallocedMem(FH_SINT32 intMemSlot, FH_UINT32 offset, FH_UINT32 *pstSrc, FH_UINT32 size);
/*
*   Name: API_ISP_ExportMallocedMem
*            Export data of a specified size from a specified offset in VMM-allocated memory.
*
*   Parameters:
*
*       [IN] FH_SINT32 intMemSlot
*            Allocated memory type, which determines the base address.
*
*       [IN]  FH_UINT32 offset
*            Offset from the base address of the selected memory.
*
*       [OUT]  FH_UINT32 *pstDst
*            Starting address at which to store exported data.
*
*       [IN]  FH_UINT32 size
*            Size of the data to export.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_ExportMallocedMem(FH_SINT32 intMemSlot, FH_UINT32 offset, FH_UINT32 *pstDst, FH_UINT32 size);
/*
*   Name: API_ISP_GetVIState
*            Get ISP runtime status information.
*
*   Parameters:
*
*       [OUT] ISP_VI_STAT_S *pstStat
*            Pointer to a ISP_VI_STAT_S structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetVIState(ISP_VI_STAT_S *pstStat);
/*
*   Name: API_ISP_SetSensorFrameRate
*            Set sensor vertical blanking to the specified multiplier.
*
*   Parameters:
*
*       [IN] int m
*            Vertical blanking multiplier, U.8; 0x100 represents 1x.
*
*   Return:
*            0 (success)
*   Note:
*       Use when the AE strategy is disabled; when enabled, frame blanking is controlled by strategy parameters. Only frame-rate reduction above 1x is supported.
*/
FH_SINT32 API_ISP_SetSensorFrameRate(int m);
/*
*   Name: API_ISP_Dump_Param
*            Copy all driver register values to the specified address.
*
*   Parameters:
*
*       [OUT] FH_UINT32 *addr
*            Address at which to store driver parameters.
*
*       [IN] FH_UINT32 *size
*            Size of data to copy.
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_Dump_Param(FH_UINT32 *addr,FH_UINT32 *size);
FH_SINT32 FUNC_DEP API_ISP_GetDebugInfo(ISP_DEBUG_INFO *pstIspDebug);
/**MIRROR*/
/*
*   Name: API_ISP_MirrorEnable
*            The ISP MIRROR module mirrors the image. The resulting pattern need not be configured; software converts it automatically.
*
*   Parameters:
*
*       [IN] MIRROR_CFG_S *pMirror
*            Pointer to a MIRROR_CFG_S structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_MirrorEnable(MIRROR_CFG_S *pMirror);
/*
*   Name: API_ISP_SetMirrorAndflip
*            Configure sensor mirroring and horizontal flipping.
*
*   Parameters:
*
*       [IN] FH_BOOL mirror
*            Mirrored (mirror=1), normal (mirror=0).
*
*       [IN]  FH_BOOL flip
*            Horizontally flipped (flip=1), normal (flip=0).
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetMirrorAndflip(FH_BOOL mirror, FH_BOOL flip);
/*
*   Name: API_ISP_SetMirrorAndflipEx
*            Configure sensor mirroring and horizontal flipping, also updating the relevant ISP Bayer configuration.
*
*   Parameters:
*
*       [IN] FH_BOOL mirror
*            Mirrored (mirror=1), normal (mirror=0).
*
*       [IN]  FH_BOOL flip
*            Horizontally flipped (flip=1), normal (flip=0).
*
*       [IN] FH_UINT32 bayer
*            Bayer format after mirroring and horizontal flipping.
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetMirrorAndflipEx(FH_BOOL mirror, FH_BOOL flip,FH_UINT32 bayer);
/*
*   Name: API_ISP_GetMirrorAndflip
*            Get the current sensor mirroring and horizontal flipping state.
*
*   Parameters:
*
*       [OUT] FH_BOOL *mirror
*            Mirrored (mirror=1), normal (mirror=0).
*
*       [OUT]  FH_BOOL *flip
*            Horizontally flipped (flip=1), normal (flip=0).
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetMirrorAndflip(FH_BOOL *mirror, FH_BOOL *flip);

/**POST_GAIN*/
/*
*   Name: API_ISP_SetPostGain
*            Set post-gain parameters.
*
*   Parameters:
*
*       [IN] const ISP_POST_GAIN_CFG *pstPostGainCfg
*            Pointer to a ISP_POST_GAIN_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       The post_gain module is currently used as part of digital gain. Avoid changing its gain arbitrarily to prevent AE strategy errors.
*/
FH_SINT32 API_ISP_SetPostGain(const ISP_POST_GAIN_CFG *pstPostGainCfg);
/*
*   Name: API_ISP_GetPostGain
*           Get post-gain parameters.
*
*   Parameters:
*
*       [OUT] ISP_POST_GAIN_CFG *pstPostGainCfg
*            Pointer to a ISP_POST_GAIN_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetPostGain(ISP_POST_GAIN_CFG *pstPostGainCfg);

/**RGBA*/
/*
*   Name: API_ISP_RgbaSendCmd
*            Set RGBA parameters using a command.
*
*   Parameters:
*
*       [] FH_UINT32 u32Cmd
*            Command number; see the RGBA_CMD_KEY enum.
*
*       []  FH_VOID *param
*            Parameter value to set.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_RgbaSendCmd(FH_UINT32 u32Cmd, FH_VOID *param);
/*
*   Name: API_ISP_GetRgbaCfg
*            Get RGBA parameter configuration.
*
*   Parameters:
*
*       [] RGBA_DEFAULT_CFG *pstRgbaDefaultCfg
*            Pointer to a RGBA_DEFAULT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_GetRgbaCfg(RGBA_DEFAULT_CFG *pstRgbaDefaultCfg);
/*
*   Name: API_ISP_GetRgbaInfo
*            Get current RGBA status.
*
*   Parameters:
*
*       [] RGBA_CURR_INFO *pstRgbaInfo
*            Pointer to a RGBA_CURR_INFO structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_GetRgbaInfo(RGBA_CURR_INFO *pstRgbaInfo);
/*
*   Name: API_ISP_GetRgbaStat
*            Get RGBA statistics.
*
*   Parameters:
*
*       [] RGBA_STAT_INFO *pstRgbaStat
*            Pointer to a RGBA_STAT_INFO structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_GetRgbaStat(RGBA_STAT_INFO *pstRgbaStat);
/*
*   Name: API_ISP_SetRgbaDpc
*            Set RGBA DPC parameters.
*
*   Parameters:
*
*       [] RGBA_DPC_CFG *pstRgbaDpc
*            Pointer to a RGBA_DPC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_SetRgbaDpc(RGBA_DPC_CFG *pstRgbaDpc);
/*
*   Name: API_ISP_GetRgbaDpc
*            Get RGBA DPC parameters.
*
*   Parameters:
*
*       [] RGBA_DPC_CFG *pstRgbaDpc
*            Pointer to a RGBA_DPC_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 FUNC_DEP API_ISP_GetRgbaDpc(RGBA_DPC_CFG *pstRgbaDpc);

/**SMART IR**/
/*
*   Name: API_ISP_SetSmartIrCfg
*            Set smart day/night switching parameters.
*
*   Parameters:
*
*       [IN] SMART_IR_CFG *pstSmartIrCfg
*            Pointer to a SMART_IR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSmartIrCfg(SMART_IR_CFG *pstSmartIrCfg);
/*
*   Name: API_ISP_GetSmartIrCfg
*            Get smart day/night switching parameters.
*
*   Parameters:
*
*       [OUT] SMART_IR_CFG *pstSmartIrCfg
*            Pointer to a SMART_IR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetSmartIrCfg(SMART_IR_CFG *pstSmartIrCfg);
/**WDR**/
/*
*   Name: API_ISP_SetWdrShortFrameMergeCfg
*            Configure the WDR short-frame merge curve using four coordinate pairs.
*
*   Parameters:
*
*       [IN] const ISP_WDR_MERGE_CFG *pstWdrMergeCfg
*            Pointer to a ISP_WDR_MERGE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetWdrShortFrameMergeCfg(const ISP_WDR_MERGE_CFG *pstWdrMergeCfg);
/*
*   Name: API_ISP_SetWdrLongFrameMergeCfg
*            Configure the WDR long-frame merge curve using four coordinate pairs.
*
*   Parameters:
*
*       [IN] const ISP_WDR_MERGE_CFG *pstWdrMergeCfg
*            Pointer to a ISP_WDR_MERGE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetWdrLongFrameMergeCfg(const ISP_WDR_MERGE_CFG *pstWdrMergeCfg);
/*
*   Name: API_ISP_GetWdrCfg
*            Get WDR configuration parameters.
*
*   Parameters:
*
*       [OUT] ISP_WDR_CFG *pstWdrCfg
*            Pointer to a ISP_WDR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetWdrCfg(ISP_WDR_CFG *pstWdrCfg);
/*
*   Name: API_ISP_SetWdrCfg
*            Set WDR configuration parameters.
*
*   Parameters:
*
*       [IN] ISP_WDR_CFG *pstWdrCfg
*            Pointer to a ISP_WDR_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetWdrCfg(ISP_WDR_CFG *pstWdrCfg);
/**FC*/

/*
*   Name: API_ISP_SetFcCfg
*            Configure false-color correction registers.
*
*   Parameters:
*
*       [IN] FC_CFG *pstFcCfg
*            Pointer to a FC_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*          Nonzero (failure; see error codes)
*
*   Note:
*      None
*/
FH_SINT32 API_ISP_SetFcCfg(FC_CFG *pstFcCfg);
/*
*   Name: API_ISP_GetFcCfg
*            Get current false-color correction parameters.
*
*   Parameters:
*
*       [] FC_CFG *pstFcCfg
*            Pointer to a FC_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*          Nonzero (failure; see error codes)
*
*   Note:
*      None
*/
FH_SINT32 API_ISP_GetFcCfg(FC_CFG *pstFcCfg);
/**OTHERS*/
/*
*   Name: API_ISP_SetCropInfo
*            Configure horizontal and vertical processing offsets for the input frame.
*
*   Parameters:
*
*       [IN] int offset_x
*            Horizontal offset.
*
*       [IN] int offset_y
*            Vertical offset.
*
*   Return:
*            0 (success)
*        -3004 (offset exceeds the input frame or is odd)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCropInfo(int offset_x,int offset_y);
/*
*   Name: *FH_ISP_Version
*            Get and print ISP version numbers.
*
*   Parameters:
*
*       [IN] FH_UINT32 print_enable
*            Print the ISP library version (1), or do not print it (0).
*
*   Return:
*            ISP library version string.
*   Note:
*       None
*/
FH_CHAR *FH_ISP_Version(FH_UINT32 print_enable);
/*
*   Name: *FH_ISPCORE_Version
*            Get and print ISP version numbers.
*
*   Parameters:
*
*       [IN] FH_UINT32 print_enable
*            Print the ISP_CORE library version (1), or do not print it (0).
*
*   Return:
*            ISP_CORE library version string.
*   Note:
*       None
*/
FH_CHAR *FH_ISPCORE_Version(FH_UINT32 print_enable);
/**FAST_BOOT**/
/*
*   Name: API_ISP_RegisterPicStartCallback
*            Callback at ISP PicStartB, usable for timing under RTT.
*
*   Parameters:
*
*       [IN] ispIntCallback cb
*            Void function pointer pointing to the callback.
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_RegisterPicStartCallback(ispIntCallback cb);
/*
*   Name: API_ISP_RegisterPicEndCallback
*            Callback at ISP PicEndP, usable for timing under RTT.
*
*   Parameters:
*
*       [IN] ispIntCallback cb
*            Void function pointer pointing to the callback.
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_RegisterPicEndCallback(ispIntCallback cb);
/*
*   Name: API_ISP_RegisterIspInitCfgCallback
*            ISP hardware initialization callback, executed once before API_ISP_Init while the ISP is not running.
*
*   Parameters:
*
*       [IN] ispInitCfgCallback cb
*            Void function pointer pointing to the callback.
*
*   Return:
*            0 (success)
*   Note:
*       None
*/
FH_SINT32 API_ISP_RegisterIspInitCfgCallback(ispInitCfgCallback cb);
/*
*   Name: API_ISP_SetBlcInitCfg
*            Initialize the BLC DC subtraction values for all channels; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const BLC_INIT_CFG *pstBlcInitCfg
*            Pointer to a BLC_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetBlcInitCfg(const BLC_INIT_CFG *pstBlcInitCfg);
/*
*   Name: API_ISP_SetWbInitCfg
*            Initialize the WB gains for all three channels; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const WB_INIT_CFG *pstWbInitCfg
*            Pointer to a WB_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetWbInitCfg(const WB_INIT_CFG *pstWbInitCfg);
/*
*   Name: API_ISP_SetCcmInitCfg
*            Initialize CCM matrix hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] CCM_INIT_CFG *pstCcmInitCfg
*            Pointer to a DPC_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCcmInitCfg(const CCM_INIT_CFG *pstCcmInitCfg);
/*
*   Name: API_ISP_SetDpcInitCfg
*            Initialize DPC hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const DPC_INIT_CFG *pstDpcInitCfg
*            Pointer to a DPC_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetDpcInitCfg(const DPC_INIT_CFG *pstDpcInitCfg);
/*
*   Name: API_ISP_SetApcInitCfg
*            Initialize APC hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const APC_INIT_CFG *pstApcInitCfg
*            Pointer to a APC_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetApcInitCfg(const APC_INIT_CFG *pstApcInitCfg);
/*
*   Name: API_ISP_SetYnrInitCfg
*            Initialize YNR hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const YNR_INIT_CFG *pstYnrInitCfg
*            Pointer to a YNR_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetYnrInitCfg(const YNR_INIT_CFG *pstYnrInitCfg);
/*
*   Name: API_ISP_SetCtrInitCfg
*            Configure contrast in hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const CTR_INIT_CFG *pstCtrInitCfg
*            Pointer to a CTR_INIT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCtrInitCfg(const CTR_INIT_CFG *pstCtrInitCfg);
/*
*   Name: API_ISP_SetSatInitCfg
*            Configure saturation in hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const SAT_INIT_CFG *pstSatInitCfg
*            Pointer to an SAT_INIT_CFG structure; see its comments for parameter details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetSatInitCfg(const SAT_INIT_CFG *pstSatInitCfg);
/*
*   Name: API_ISP_SetGammaModeInitCfg
*            Configure hardware registers for the supplied gamma mode; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const GAMMA_MODE_INIT_CFG *pstGammaModeInitCfg
*            Gamma mode to configure.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetGammaModeInitCfg(const GAMMA_MODE_INIT_CFG *pstGammaModeInitCfg);
/*
*   Name: API_ISP_SetCGammaInitCfg
*            Configure the C gamma table in hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const GAMMA_INIT_CFG *pstCGammaInitCfg
*            Pointer to a GAMMA_INIT_CFG structure containing the C gamma table to configure.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCGammaInitCfg(const GAMMA_INIT_CFG *pstCGammaInitCfg);
/*
*   Name: API_ISP_SetYGammaInitCfg
*            Configure the Y gamma table in hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const GAMMA_INIT_CFG *pstYGammaInitCfg
*            Pointer to a GAMMA_INIT_CFG structure containing the Y gamma table to configure.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetYGammaInitCfg(const GAMMA_INIT_CFG *pstYGammaInitCfg);
/*
*   Name: API_ISP_SetLtmInitCfg
*            Configure the LTM table in hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const LTM_INIT_CFG *pstLtmInitCfg
*            Pointer to an LTM_INIT_CFG structure containing the LTM table to configure.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetLtmInitCfg(const LTM_INIT_CFG *pstLtmInitCfg);
/*
*   Name: API_ISP_SetIspGainInitCfg
*            Configure ISP gain in hardware registers; call from API_ISP_RegisterIspInitCfgCallback.
*
*   Parameters:
*
*       [IN] const ISP_GAIN_INIT_CFG *pstIspGainInitCfg
*            Pointer to an ISP_GAIN_INIT_CFG structure containing the ISP gain to configure.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetIspGainInitCfg(const ISP_GAIN_INIT_CFG *pstIspGainInitCfg);
/*
*   Name: API_ISP_SetDehazeFltModeInitCfg
*            Configure Dehaze Filter Config in hardware registers.
*
*   Parameters:
*
*       [IN] FH_UINT8 mode
*            Dehaze FIlter Config mode。
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetDehazeFiltModeInitCfg(FH_UINT8 mode);
/**CCM**/
/*
*   Name: API_ISP_SetCcmCfg
*            Configure CCM.
*
*   Parameters:
*
*       [IN] CCM_TABLE *pstCcmCfg
*             Pointer to a CCM_TABLE structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCcmCfg(CCM_TABLE *pstCcmCfg);
/*
*   Name: API_ISP_GetCcmCfg
*           Get CCM.
*
*   Parameters:
*
*       [IN] CCM_TABLE *pstCcmCfg
*             Pointer to a CCM_TABLE structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetCcmCfg(CCM_TABLE *pstCcmCfg);
/*
*   Name: API_ISP_SetCcm2Cfg
*            Configure CCM2.
*
*   Parameters:
*
*       [IN] ISP_CCM_CFG *pstCcmCfg
*             Pointer to a ISP_CCM_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCcm2Cfg(ISP_CCM_CFG *pstCcmCfg);
/*
*   Name: API_ISP_GetCcm2Cfg
*           Get CCM2.
*
*   Parameters:
*
*       [IN] ISP_CCM_CFG *pstCcmCfg
*             Pointer to a ISP_CCM_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetCcm2Cfg(ISP_CCM_CFG *pstCcmCfg);
/*
*   Name: API_ISP_SetCcmHwCfg
*            Configure CCM parameters in hardware registers.
*
*   Parameters:
*
*       [IN] const ISP_CCM_CFG *pstCcmCfg
*             Pointer to a ISP_CCM_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCcmHwCfg(const ISP_CCM_CFG *pstCcmCfg);
/*
*   Name: API_ISP_GetCcmHwCfg
*            Get CCM parameters from hardware registers.
*
*   Parameters:
*
*       [OUT] ISP_CCM_CFG *pstCcmCfg
*            Pointer to a ISP_CCM_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetCcmHwCfg(ISP_CCM_CFG *pstCcmCfg);
/*
*   Name: API_ISP_SetCcm2HwCfg
*            Configure CCM2 parameters in hardware registers.
*
*   Parameters:
*
*       [IN] const ISP_CCM_CFG *pstCcmCfg
*             Pointer to a ISP_CCM_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetCcm2HwCfg(const ISP_CCM_CFG *pstCcmCfg);
/*
*   Name: API_ISP_GetCcm2HwCfg
*            Get CCM2 parameters from hardware registers.
*
*   Parameters:
*
*       [OUT] ISP_CCM_CFG *pstCcmCfg
*            Pointer to a ISP_CCM_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetCcm2HwCfg(ISP_CCM_CFG *pstCcmCfg);
/**DEHAZE**/
/*
*   Name: API_ISP_SetDehazeCfg
*           Set dehaze parameters.
*
*   Parameters:
*
*       [IN] ISP_DEHAZE_CFG *pstDehazeCfg
*             Pointer to a ISP_DEHAZE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetDehazeCfg(ISP_DEHAZE_CFG *pstDehazeCfg);
/*
*   Name: API_ISP_GetDehazeCfg
*           Get dehaze parameters.
*
*   Parameters:
*
*       [OUT] ISP_DEHAZE_CFG *pstDehazeCfg
*             Pointer to a ISP_DEHAZE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetDehazeCfg(ISP_DEHAZE_CFG *pstDehazeCfg);
/*
*   Name: API_ISP_SetDeCfg
*           Set dark enhancement parameters.
*
*   Parameters:
*
*       [IN] ISP_DE_CFG *pstDeCfg
*             Pointer to a ISP_DE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetDeCfg(ISP_DE_CFG *pstDeCfg);
/*
*   Name: API_ISP_GetDeCfg
*           Get dark enhancement parameters.
*
*   Parameters:
*
*       [OUT] ISP_DE_CFG *pstDeCfg
*             Pointer to a ISP_DE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetDeCfg(ISP_DE_CFG *pstDeCfg);
/**LCE**/
/*
*   Name: API_ISP_SetLceCfg
*           Set local chroma parameters.
*
*   Parameters:
*
*       [IN] ISP_LCE_CFG *pstLceCfg
*             Pointer to a ISP_LCE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetLceCfg(ISP_LCE_CFG *pstLceCfg);
/*
*   Name: API_ISP_GetLceCfg
*           Get local chroma parameters.
*
*   Parameters:
*
*       [OUT] ISP_LCE_CFG *pstLceCfg
*             Pointer to a ISP_LCE_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetLceCfg(ISP_LCE_CFG *pstLceCfg);

/** STATISTICS **/
/*
*   Name: API_ISP_GetAeStat
*            Get AE statistics.
*
*   Parameters:
*
*       [OUT] ISP_AE_STAT * pstAeStat
*            Pointer to a ISP_AE_STAT structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAeStat(ISP_AE_STAT * pstAeStat);
/*
*   Name: API_ISP_SetAeStatCfg
*            Set AE statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const ISP_AE_STAT_CFG *pstAeStatCfg
*            Pointer to a ISP_AE_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAeStatCfg(const ISP_AE_STAT_CFG *pstAeStatCfg);
/*
*   Name: API_ISP_GetAeStatCfg
*            Get AE statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] ISP_AE_STAT_CFG *pstAeStatCfg
*            Pointer to a ISP_AE_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAeStatCfg(ISP_AE_STAT_CFG *pstAeStatCfg);
/*
*   Name: API_ISP_GetAFStat
*           Read AF statistics.
*
*   Parameters:
*
*       [OUT] ISP_AF_STAT *pstAfStat
*            Pointer to a ISP_AF_STAT structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAFStat(ISP_AF_STAT *pstAfStat);
/*
*   Name: API_ISP_SetAFStatCfg
*            Set AF statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const ISP_AF_STAT_CFG *pstAfStatCfg
*            Pointer to a ISP_AF_STAT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       1. AF windows win0 and win1 must not overlap, or statistics may be incorrect.
*       2. The input range for statistics window size is 0-512; the effective size is 2-512.
*       3. Statistics window sizes and offsets support even values only; the API automatically adjusts odd inputs to even values.
*/
FH_SINT32 API_ISP_SetAFStatCfg(const ISP_AF_STAT_CFG *pstAfStatCfg);
/*
*   Name: API_ISP_GetAFStatCfg
*            Get AF statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] const ISP_AF_STAT_CFG *pstAfStatCfg
*            Pointer to a ISP_AF_STAT_CFG structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAFStatCfg(ISP_AF_STAT_CFG *pstAfStatCfg);
/*
*   Name: API_ISP_GetAwbStat
*            Get AWB 3*3 statistics.
*
*   Parameters:
*
*       [OUT] ISP_AWB_STAT * pstAwbStat
*            Pointer to a ISP_AWB_STAT structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAwbStat(ISP_AWB_STAT * pstAwbStat);
/*
*   Name: API_ISP_SetAwbStatCfg
*            Set AWB 3*3 statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const ISP_AWB_STAT_CFG *pstAwbStatCfg
*            Pointer to a ISP_AWB_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       After calculation, supplied parameters may differ from retrieved parameters due to alignment.
*/
FH_SINT32 API_ISP_SetAwbStatCfg(const ISP_AWB_STAT_CFG *pstAwbStatCfg);
/*
*   Name: API_ISP_GetAwbStatCfg
*            Get AWB 3*3 statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] ISP_AWB_STAT_CFG *pstAwbStatCfg
*            Pointer to a ISP_AWB_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAwbStatCfg(ISP_AWB_STAT_CFG *pstAwbStatCfg);

/*
*   Name: API_ISP_GetAwbAdvStat
*            Get advanced AWB statistics.
*
*   Parameters:
*
*       [OUT] ISP_AWB_ADV_STAT * pstAwbAdvStat
*            Pointer to a ISP_AWB_ADV_STAT structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       The default number of statistics windows is 16*16; API_ISP_SetAwbAdvStatCfg can reconfigure it up to 32*32.
*       Example:
*              ISP_AWB_ADV_STAT awbAdvStat[256];  // 256 is the default window count; if changed, get the current count with API_ISP_GetAwbAdvStatCfg
*              API_ISP_GetAwbAdvStat(awbAdvStat);
*/
FH_SINT32 API_ISP_GetAwbAdvStat(ISP_AWB_ADV_STAT * pstAwbAdvStat);
/*
*   Name: API_ISP_SetAwbAdvStatCfg
*            Set advanced AWB statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const ISP_AWB_ADV_STAT_CFG *pstAwbStatCfg
*            Pointer to a ISP_AWB_ADV_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetAwbAdvStatCfg(const ISP_AWB_ADV_STAT_CFG *pstAwbStatCfg);
/*
*   Name: API_ISP_GetAwbAdvStatCfg
*            Get advanced AWB statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] ISP_AWB_ADV_STAT_CFG *pstAwbStatCfg
*            Pointer to a ISP_AWB_ADV_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetAwbAdvStatCfg(ISP_AWB_ADV_STAT_CFG *pstAwbStatCfg);

/*
*   Name: API_ISP_GetShortAwbStat
*            Get short-frame AWB 8*8 statistics.
*
*   Parameters:
*
*       [OUT] ISP_AWB_FRONT_STAT * pstAwbFrontStat
*            Pointer to a ISP_AWB_FRONT_STAT structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetShortAwbStat(ISP_AWB_FRONT_STAT * pstAwbFrontStat);
/*
*   Name: API_ISP_SetShortAwbStatCfg
*            Set short-frame AWB 8*8 statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const ISP_AWB_STAT_CFG * pstAwbFrontStatCfg
*            Pointer to a ISP_AWB_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       After calculation, supplied parameters may differ from retrieved parameters due to alignment.
*/
FH_SINT32 API_ISP_SetShortAwbStatCfg(const ISP_AWB_STAT_CFG * pstAwbFrontStatCfg);
/*
*   Name: API_ISP_GetShortAwbStatCfg
*            Get short-frame AWB 8*8 statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] ISP_AWB_STAT_CFG * pstAwbFrontStatCfg
*            Pointer to a ISP_AWB_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetShortAwbStatCfg(ISP_AWB_STAT_CFG * pstAwbFrontStatCfg);
/*
*   Name: API_ISP_GetHistStat
*            Get histogram statistics.
*
*   Parameters:
*
*       [OUT] ISP_HIST_STAT *psthistStat
*            Pointer to a ISP_HIST_STAT structure; see its definition for member details.
*
*   Return:
*            0 (success)
*            Nonzero (failure; see error codes)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetHistStat(ISP_HIST_STAT *psthistStat);
/*
*   Name: API_ISP_SetHistStatCfg
*            Set histogram statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const ISP_HIST_STAT_CFG *pstHistStatCfg
*            Pointer to a ISP_HIST_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetHistStatCfg(const ISP_HIST_STAT_CFG *pstHistStatCfg);
/*
*   Name: API_ISP_GetHistStatCfg
*            Get histogram statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] ISP_HIST_STAT_CFG *pstHistStatCfg
*            Pointer to a ISP_HIST_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetHistStatCfg(ISP_HIST_STAT_CFG *pstHistStatCfg);
/**GLOBAL_STAT**/
/*
*   Name: API_ISP_GetGlobeStat
*            Get global statistics.
*
*   Parameters:
*
*       [OUT] GLOBE_STAT *pstGlobeStat
*            Pointer to a GLOBE_STAT structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       Example:
*               GLOBE_STAT glStat[256];  // 256 is the default window count; if changed, get the current count with API_ISP_GetGlobeStatCfg
*               API_ISP_GetGlobeStat(glStat);
*/
FH_SINT32 API_ISP_GetGlobeStat(GLOBE_STAT *pstGlobeStat);
/*
*   Name: API_ISP_SetGlobeStatCfg
*            Set global statistics configuration parameters.
*
*   Parameters:
*
*       [IN] const GLOBE_STAT_CFG *pstGlobeStatCfg
*            Pointer to a GLOBE_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_SetGlobeStatCfg(const GLOBE_STAT_CFG *pstGlobeStatCfg);
/*
*   Name: API_ISP_GetGlobeStatCfg
*            Get global statistics configuration parameters.
*
*   Parameters:
*
*       [OUT] GLOBE_STAT_CFG *pstGlobeStatCfg
*            Pointer to a GLOBE_STAT_CFG structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetGlobeStatCfg(GLOBE_STAT_CFG *pstGlobeStatCfg);
/*
*   Name: API_ISP_GetDehazeStat
*            Get dehaze statistics.
*
*   Parameters:
*
*       [OUT] DEHAZE_STAT *pstDehazeStat
*            Pointer to a DEHAZE_STAT structure; see its definition for member details.
*
*   Return:
*           0 (success)
*           Nonzero (failure; see error codes)
*
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetDehazeStat(DEHAZE_STAT *pstDehazeStat);
/*
*   Name: API_ISP_GetFirstStageParam
*            Get ISP image parameters and GPIO pull-high delay passed to the small-image ISP by the first stage.
*
*   Parameters:
*
*       [OUT] ISP_SENSOR_COMMON_CMD_DATA0 *pstFirstStageParamCfg
*            Pointer to a ISP_SENSOR_COMMON_CMD_DATA0 structure; see its definition for member details.
*
*   Return:
*        0 (success)
*        -1 (sensor callbacks have not been registered)
*   Note:
*       None
*/
FH_SINT32 API_ISP_GetFirstStageParam(ISP_SENSOR_COMMON_CMD_DATA0 *pstFirstStageParamCfg);

#ifdef __cplusplus
#if __cplusplus
}
#endif
#endif /* __cplusplus */

#endif /*_ISP_API_H_*/
