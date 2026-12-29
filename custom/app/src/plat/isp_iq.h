/*
 * isp_iq.h — the factory picture profile of the sensor (sensor/<sensor>_attr.hex).
 * The format and origin are in the header of isp_iq.c.
 */
#ifndef ISP_IQ_H
#define ISP_IQ_H

/* Read and decrypt the profile. Call before isp_core_start: the profile decides
 * whether DRC is enabled. On failure the previous tuning remains (built-in tables). */
int isp_iq_load(const char *path, int night);
int isp_iq_loaded(void);

/* Auto exposure target from the profile, in isp_ae.c units; 0 — no profile, take your own. */
unsigned isp_iq_ae_target(void);

/* Gamma, DRC, saturation and contrast from the profile onto a running ISP: the curves go to the driver and take effect from
 * the next frame. After isp_core_start. gain is U.6, 64 = 1.0x. */
int isp_iq_start(int ispfd, unsigned gain);

/* Parameters depending on gain and exposure time (lines): saturation, contrast, DRC, noise reduction and
 * sharpness. Call after isp_iq_start and after every AE step. */
void isp_iq_by_gain(unsigned gain, unsigned intt);

/* Colour matrix for the current light. White balance gains in any units,
 * only their ratio matters. Call after isp_iq_start and after every AWB step. */
void isp_iq_by_wb(unsigned r_gain, unsigned b_gain);

/* Change the active profile: night=1 — night (under IR), 0 — day. Re-uploads gamma, DRC,
 * noise reduction and sharpness; the AE target has to be re-read afterwards (isp_iq_ae_target). Returns 1
 * if the profile changed, 0 — nothing to change (the same one, or the night one is not loaded), -1 — driver failure. */
int isp_iq_set_night(int ispfd, int night, unsigned gain, unsigned intt);

#endif /* ISP_IQ_H */
