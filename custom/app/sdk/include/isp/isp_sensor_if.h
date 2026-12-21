#ifndef _ISP_SENSOR_IF_H_
#define _ISP_SENSOR_IF_H_

#include "types/type_def.h"
#include "isp_common.h"

#ifdef __cplusplus
#if __cplusplus
extern "C"
{
#endif
#endif /* __cplusplus */
#pragma pack(4)

#define MIRROR_FLIP_BAYER_FORMATE_SIZE    16   // size of the data returned by the get_sensor_mirror_flip_bayer_format callback
#define USER_AWB_GAIN_SIZE                48   // size of the data returned by the get_user_awb_gain callback
#define USER_LTM_CURVE_SIZE               512  // size of the data returned by the get_user_ltm_curve callback
#define SENSOR_AWB_GAIN_SIZE              12   // size of the data passed to the get_awb_gain/set_awb_gain callbacks
#define SENSOR_USER_DEFINED_DATA_SIZE     512  // size of the data returned via the SENSOR_USER_DEFINED_DATA* data pointer

typedef struct _Sensor_AE_Default_S
{
    unsigned int  minIntt;  // minimum exposure time, in lines
    unsigned int  maxIntt;  // maximum exposure time (without frame rate reduction), in lines
    unsigned int  minAGain;  // minimum exposure gain, U.6 precision
    unsigned int  maxAGain;  // maximum exposure gain, U.6 precision
    unsigned int  fullLineStd;  // frame height (without frame rate reduction)
    unsigned int  MinRstLine;  // minimum number of reset lines used when computing the maximum exposure time
}Sensor_AE_Default_S;

typedef struct _Sensor_AE_INFO_S
{
    unsigned int  currIntt;  // current exposure time, in lines
    unsigned int  currAGain;  // current exposure gain, U.6 precision
    unsigned int  currHsf;  // current line frequency
    unsigned int  currFrameH;  // current frame height
}Sensor_AE_INFO_S;

typedef union
{
    unsigned int dw[128];
} SENSOR_USER_DEFINED_DATA;

/**
 * @brief		ISP sensor interface. Every sensor module implements this interface in order
 *				to plug into the ISP; installing a sensor adds it to the ISP Core.
 */
struct isp_sensor_if		// module interface
{
	FH_CHAR*	name;			/*!< sensor name */

/**
 * @brief		Get the configured frame geometry.
 * @param[in]	none
 * @return 		frame geometry
 */
	FH_SINT32 	(*get_vi_attr)(ISP_VI_ATTR_S *vi_attr);

/**
 * @brief		Set horizontal and vertical flipping of the sensor image.
 * @param[in]	sensor_en_stat: bit 0 = flip (vertical), bit 1 = mirror (horizontal)
 * @return 		none
 */
	FH_SINT32	(*set_flipmirror)(FH_UINT32 sensor_en_stat);

/**
 * @brief		Get horizontal and vertical flipping of the sensor image.
 * @param[out]	sensor_en_stat: bit 0 = flip (vertical), bit 1 = mirror (horizontal)
 * @return 		none
 */
	FH_SINT32	(*get_flipmirror)(FH_UINT32 *sensor_en_stat);

/**
 * @brief		Set the iris aperture.
 * @param[in]	none
 * @return 		the iris aperture that was set
 */
	FH_SINT32	(*set_iris)(FH_UINT32 iris);

/**
 * @brief		Sensor initialization.
 * @param[in]	none
 * @return 		none
 */
	FH_SINT32	(*init)(FH_VOID);

/**
 * @brief		Sensor reset.
 * @param[in]	none
 * @return 		none
 */
	FH_VOID		(*reset)(FH_VOID);

/**
 * @brief		Sensor shutdown.
 * @param[in]	none
 * @return 		none
 */
	FH_SINT32	(*deinit)(FH_VOID);

	FH_SINT32	(*set_sns_fmt)(int format);

	/**
 * @brief		sensor
 * @param[in]
 * @return
 */
	FH_SINT32   (*kick)(FH_VOID);

	FH_SINT32	(*set_sns_reg)(FH_UINT16 addr, FH_UINT16 data);

	FH_SINT32	(*set_exposure_ratio)(FH_UINT32 exposure_ratio);

	FH_SINT32	(*get_exposure_ratio)(FH_UINT32 *exposure_ratio);

	FH_SINT32	(*get_sensor_attribute)(char * name,FH_UINT32 *value);

	FH_SINT32	(*set_lane_num_max)(FH_UINT32 lane_num_max);

	FH_SINT32	(*get_sns_reg)(FH_UINT16 addr, FH_UINT16 *data);

	FH_SINT32	(*get_awb_gain)(FH_UINT32 *awb_gain);

	FH_SINT32	(*set_awb_gain)(FH_UINT32 *awb_gain);

	SENSOR_USER_DEFINED_DATA*		data;

	FH_SINT32	(*common_if)(unsigned int cmd, ISP_SENSOR_COMMON_CMD_DATA0* data0, ISP_SENSOR_COMMON_CMD_DATA1* data1);

// new add interface

/**
 * @brief		Get the sensor's default configuration.
 * @param[out]	for this sensor in its current configuration: min/max exposure time in lines; min/max gain, U.6 precision; frame height; maximum exposure time in lines when frame rate reduction is allowed
 * @return 		0
 */
	FH_SINT32	(*get_sns_ae_default)(Sensor_AE_Default_S *sensAEDefault);

/**
 * @brief		Get the sensor's current exposure state.
 * @param[out]	current exposure time in lines; current exposure gain, U.6; current line frequency; current frame height
 * @return 		0
 */
	FH_SINT32	(*get_sns_ae_info)(Sensor_AE_INFO_S *sensAEInfo);

/**
 * @brief		Set the sensor exposure time.
 * @param[in]	exposure time to program, in lines; fNo: frame number, used only in WDR mode, 0 = frame 0, 1 = frame 1 and so on.
 *				If the long and short frames take effect at different times, program them separately per frame number; if at the same time, handle them all under fNo = 0.
 * @return 		0
 */
	FH_SINT32	(*set_sns_intt)(FH_UINT32 intt, FH_UINT8 fNo);

/**
 * @brief		Get the exposure time that can actually be programmed right now.
 * @param[inout]	in: the exposure time requested, in lines; out: the exposure time that can actually be programmed, in lines. If the sensor imposes no limit, just return.
 * @return		0
 */
	FH_SINT32	(*calc_sns_valid_intt)(FH_UINT32 *u32Intt);

/**
 * @brief		Set the sensor gain.
 * @param[in]	gain: sensor gain, 6 fractional bits (0x40 means x1.0); fNo: frame number, used only in WDR mode, 0 = frame 0, 1 = frame 1 and so on.
 *				If the long and short frames take effect at different times, program them separately per frame number; if at the same time, handle them all under fNo = 0.
 * @return 		0
 */
	FH_SINT32	(*set_sns_gain)(FH_UINT32 again, FH_UINT8 fNo);

/**
 * @brief		Get the gain value that can actually be programmed right now.
 * @param[inout]	in: the gain requested, 6 fractional bits (0x40 means x1.0); out: the gain that can actually be programmed, 6 fractional bits (0x40 means x1.0). If the sensor imposes no limit, just return.
 * @return 		0
 */

	FH_SINT32	(*calc_sns_valid_gain)(FH_UINT32 *u32Gain);

/**
 * @brief		Set the sensor frame height, in order to reduce the frame rate.
 * @param[in]	frame_H: frame height, used to lengthen the exposure time by lowering the frame rate
 * @return		none
 */
	FH_SINT32	(*set_sns_frame_height)(FH_UINT32 frameH);

/**
 * @brief		Get the bayer patterns for the sensor's mirror/flip combinations.
 * @param[in]	none
 * @return		pointer to the bayer values; sensor.h declares the array in this form:
* static unsigned int MirrorFlipBayerFormat[4]=
	{
		pattern for normal output, pattern when flipped, pattern when mirrored, pattern when both flipped and mirrored
	};
 */
 	FH_UINT32*	(*get_sensor_mirror_flip_bayer_format)(void);
/**
 * @brief		Get a pointer to the white balance parameters for a given colour temperature.
 * @param[in]	idx: parameter index; each index selects the white balance parameters of a different colour temperature
 * @return		pointer to the white balance parameters. Four colour temperatures of r/g/b gain are supported; sensor.h declares the array in this form:
 * static unsigned int AwbGain[4][3] = {
		{rgain, ggain, bgain},// colour temperature 0
		{rgain, ggain, bgain},// colour temperature 1
		{rgain, ggain, bgain},// colour temperature 2
		{rgain, ggain, bgain},// colour temperature 3
};
 */
 	FH_UINT32*	(*get_user_awb_gain)(FH_UINT32 idx);
/**
 * @brief		Return a pointer to the LTM parameters selected by the given index.
 * @param[in]	idx: parameter index; each index selects a different set of LTM parameters
 * @return		pointer to the LTM parameters; one curve corresponds to 128 registers
 */
 	FH_UINT32*	(*get_user_ltm_curve)(FH_UINT32 idx);
/**
 * @brief		Report whether the sensor is connected. Only used for multi-sensor RTT setups.
 * @param[in]	none
 * @return		0 = not connected, 1 = connected
 */
 	FH_SINT32	(*is_sensor_connect)(void);
};

enum COMMON_IF_CMD{
    CMD_INIT = 0,
    CMD_MAP_INTT_GAIN = 1,
    CMD_GET_BLC_VALUE = 2,
    CMD_GET_GPIO_PARAM = 3,
    COMMON_IF_CMD_DUMMY =0xffffffff,
};

struct isp_sensor_if* Sensor_Create(void);
FH_VOID Sensor_Destroy(struct isp_sensor_if *s_if);

#pragma pack()
#ifdef __cplusplus
#if __cplusplus
}
#endif
#endif /* __cplusplus */

#endif /* _ISP_SENSOR_H_ */
