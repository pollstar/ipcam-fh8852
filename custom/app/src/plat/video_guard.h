/* Сторож видеоустройств на случай аварийной смерти vrec — см. video_guard.c */
#ifndef VIDEO_GUARD_H
#define VIDEO_GUARD_H

#include <signal.h>

int  video_guard_start(volatile sig_atomic_t *stop);	/* до первого открытия видеоустройств */
int  video_guard_arm(void);		/* всё открыто, сенсор ещё не пущен */
void video_guard_disarm(void);		/* сенсор остановлен, дальше разбираем сами */
void video_guard_end(void);

#endif /* VIDEO_GUARD_H */
