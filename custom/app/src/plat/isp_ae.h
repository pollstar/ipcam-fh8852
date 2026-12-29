/* Auto exposure on top of our own ISP. Details are in isp_ae.c. */
#ifndef ISP_AE_H
#define ISP_AE_H

struct isp_ae_info {
	unsigned luma;		/* measured brightness, linear, before the gammas */
	unsigned target;	/* the target we are heading to; twice as high when overexposed */
	unsigned intt;		/* current exposure time in lines */
	unsigned gain;		/* current gain, U.6 (64 = 1.0x) */
	int	 settled;	/* how many steps in a row the error has been inside the band */
};

/* target: target brightness in metering units; 0 — take the default (40). */
int  isp_ae_init(unsigned target);
/* Change the target on the fly (day/night); 0 — default. Call from the same thread as isp_ae_step. */
void isp_ae_set_target(unsigned target);
void isp_ae_close(void);

/* One controller step. Returns:
 *   -1 error or statistics not ready
 *    0 nothing changed (inside the dead band)
 *    1 changed the exposure time
 *    2 changed the gain
 *    3 changed both
 * info may be passed as NULL. */
int  isp_ae_step(struct isp_ae_info *info);

#endif
