/* Automatic white balance. Details are in isp_awb.c. */
#ifndef ISP_AWB_H
#define ISP_AWB_H

struct isp_awb_info {
	unsigned r_gain;	/* gains, 512 = 1.0x; green is always 512 */
	unsigned b_gain;
	unsigned cells;		/* how many cells out of 256 were considered grey */
};

/* Call after isp_core_start: the initial gains are taken from the registers. */
void isp_awb_init(void);

/* Current gains without a step. */
void isp_awb_get(struct isp_awb_info *info);

/* Rewrite the gains after isp_core_flipmirror_live: red and blue swap places. */
void isp_awb_reapply(void);

/* One step: 1 — gains changed, 0 — nothing to change,
 * -1 — no statistics or too little grey in the frame. info may be passed as NULL. */
int  isp_awb_step(struct isp_awb_info *info);

#endif
