/*
 * isp_sensor.h — sensor bring-up for our own ISP, bypassing libisp.
 * What each step does and where the order comes from is in the header of isp_sensor.c.
 */
#ifndef ISP_SENSOR_H
#define ISP_SENSOR_H

#include <stdint.h>

/* Create the driver, check communication, read the resolution, init + reset + format.
 * The resolution is returned to the caller: the ISP is configured from it, not from hardcoded numbers. */
int isp_sensor_up(uint32_t *width, uint32_t *height);

/* Arm VI and statistics: ioctl 0x6919 to /dev/isp. Call AFTER configuring the
 * registers and BEFORE starting the pipeline — that is where it stands in the stock isp_core_resume. */
/* The get_sensor_attribute hook of the brought-up sensor, or NULL. Needed by isp_set_vi_pol. */
int (*isp_sensor_attr_hook(void))(char *name, uint32_t *value);

/* MIPI receiver configuration (the stock mipi_init). lanes is the number of MIPI lanes,
 * mode_param is the second byte of the mode table record; stock takes both from the table
 * of its sensor driver. Opens and closes its own /dev/isp descriptor. */
int isp_mipi_init(unsigned lanes, unsigned rate_code, int wdr);

/* Start the ISP in the driver (ioctl 0x690a -> isp_start). The stock isp_core_init
 * sends it first, before mapping the registers. */
int isp_core_driver_start(int ispfd);

int isp_sensor_arm(int ispfd);

/* Start the stream from the sensor. The last step, after the ISP pipeline has started. */
int isp_sensor_kick(void);

void isp_sensor_down(void);

/* Set the exposure time in lines (--exposure). There is no auto exposure, after
 * initialisation the exposure time equals almost the whole frame — in light this is
 * overexposure. A smaller value = a shorter exposure. */
int cv2003_exposure_lines(unsigned lines);
int cv2003_gain_u6(unsigned gain);

/* Mirror and flip: bit 0 flip, bit 1 mirror. Together with isp_core_flipmirror(). */
int cv2003_flipmirror(unsigned bits);

/* Stop the sensor stream, touching nothing else. For the guard (video_guard.c). */
int cv2003_stream_off(void);

/* From cv2003_sensor.c. */
struct isp_sensor_if;
extern struct isp_sensor_if *Sensor_Create(void);

#endif /* ISP_SENSOR_H */
