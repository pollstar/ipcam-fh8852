/* Opening the frame consumers — see media_consumers.c */
#ifndef MEDIA_CONSUMERS_H
#define MEDIA_CONSUMERS_H

enum media_consumer {
	MEDIA_CONS_MEDIA = 0,	/* /dev/media_process */
	MEDIA_CONS_ENC,		/* /dev/enc  (VENC, hhe) */
	MEDIA_CONS_JPEG,	/* /dev/jpeg */
	MEDIA_CONS_BGM,		/* /dev/bgm  */
	MEDIA_CONS_COUNT
};

int  media_process_open(void);		/* before the first open of /dev/isp */
int  media_consumers_open(void);
void media_consumers_close(void);
int  media_consumers_fd(enum media_consumer which);

#endif /* MEDIA_CONSUMERS_H */
