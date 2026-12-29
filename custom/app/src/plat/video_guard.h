/* Guard of the video devices in case vrec dies abnormally — see video_guard.c */
#ifndef VIDEO_GUARD_H
#define VIDEO_GUARD_H

#include <signal.h>

int  video_guard_start(volatile sig_atomic_t *stop);	/* before the first opening of the video devices */
int  video_guard_arm(void);		/* everything is open, the sensor is not started yet */
void video_guard_disarm(void);		/* sensor is stopped, from here on we tear down ourselves */
void video_guard_end(void);

#endif /* VIDEO_GUARD_H */
