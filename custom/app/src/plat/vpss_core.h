/*
 * vpss_core.h — свой VPSS поверх /dev/isp, мимо libdsp.
 * Откуда взяты команды и почему порядок обязателен — в шапке vpss_core.c.
 */
#ifndef VPSS_CORE_H
#define VPSS_CORE_H

#include <stdint.h>

/* Каналов пять: драйвер проверяет chn > 4 (сток 0x3349c4, 0x334f38). */
#define VPSS_MAX_CHN 4

/* Открыть /dev/isp: у стока VPSS живёт на том же устройстве, что и ISP. */
int vpss_open(void);
void vpss_close(void);

/* Подъём памяти целиком, как FH_VPSS_SysInitMem у стока: системная, затем
 * буферы всех используемых каналов. Звать ПЕРВОЙ: пока системная память не
 * отдана драйверу, контекст канала нулевой и set_chn_attr роняет ядро. */
int vpss_init_mem_all(void);

/* Шаги подъёма памяти по отдельности — для пошаговой проверки. */
int vpss_sys_init_mem(void);
int vpss_get_chn_capality(unsigned chn, uint32_t out[2]);
int vpss_query_use_cache(uint32_t *use_cache);
int vpss_chn_init_mem(unsigned chn, uint32_t cap0, uint32_t cap1, int use_cache);

/* Вход: размеры с сенсора. Оба должны быть чётными и больше 15. */
int vpss_set_vi_attr(uint32_t width, uint32_t height);

/* Канал: атрибуты -> включение -> открытие -> режим вывода. */
int vpss_set_chn_attr(unsigned chn, uint32_t width, uint32_t height);
int vpss_enable(unsigned chn);
int vpss_open_chn(unsigned chn);
/* Режимы вывода канала. Числа — индексы в таблице имён из .rodata isp.ko
 * (0x1aac0, шаг 10 байт); границы подтверждены проверками cmp #1 и cmp #5
 * в vpu_set_chn_size_and_vomode (0x11658). */
#define VPSS_VO_BLK      0u
#define VPSS_VO_SCAN     1u
#define VPSS_VO_TILE192  2u
#define VPSS_VO_TILE224  3u
#define VPSS_VO_TILE256  4u
#define VPSS_VO_RGB888   5u
#define VPSS_VO_YUYV     6u

/* Задать режим вывода канала (nr=164). Имя обманчиво: команда зовёт
 * vpu_set_chn_size_and_vomode, а тот — vpu_set_chn_output и
 * vpu_loopbuf_init_cfg, то есть настраивает выход канала и его кольцевой
 * буфер. Без неё канал открыт, но кольцо не настроено. */
int vpss_set_vo_mode(unsigned chn, uint32_t mode);

/* Готовый кадр: что о нём сообщает драйвер. Полей в ответе больше, здесь
 * только те, чьё назначение подтверждено сверкой с буфером канала. */
struct vpss_frame {
	uint32_t index;		/* его же вернуть в vpss_release_frame */
	uint32_t paddr;		/* яркость */
	uint32_t paddr_c;	/* цветность */
	uint32_t width;
	uint32_t height;
	uint32_t planes;	/* число плоскостей: 1, либо 4 при формате 5 */
	uint32_t format;	/* код формата из [канал+0x274] */
};

/* Забрать кадр (ждать не дольше timeout_ms) и вернуть буфер железу.
 * Без возврата буфер остаётся занятым и вход переполняется. */
int vpss_get_frame(unsigned chn, unsigned timeout_ms, struct vpss_frame *out);
int vpss_release_frame(unsigned chn, uint32_t index);

/* Кадр яркости канала 0, уменьшенный в 8 раз, — вход для bgm.ko. VPU пишет его сам, буферы (три, по кругу) драйвер
 * выделяет вместе с каналом. Ждёт СЛЕДУЮЩИЙ кадр, до секунды; возвращать буфер не нужно. */
struct vpss_luma {
	uint32_t w, h, stride;
	uint32_t paddr;
	uint64_t pts;
};
int vpss_get_bgm(struct vpss_luma *out);

/* Прочитать атрибуты входа. Побочный эффект, ради которого это и нужно:
 * драйвер при этом размораживает видео (vpu_unfreeze_video) — снимает
 * признак [группа+0x318] и включает открытые каналы. Сток зовёт регулярно.
 * out может быть NULL. */
int vpss_get_vi_attr(uint32_t out[3]);

/* Коррекция дисторсии — выключить (nr=185). Ширину и высоту передавать
 * настоящие: нулевую ширину драйвер отвергает и при выключённой коррекции. */
int vpss_set_ldc_off(unsigned w, unsigned h);

/* Частота кадров канала (nr=120): num кадров за den секунд. Ноль в любом
 * из двух чисел драйвер отвергает. */
int vpss_set_frm_ctrl(unsigned chn, unsigned num, unsigned den);

/* Настройка управления кадрами (nr=164). Сток зовёт после открытия канала. */
int vpss_get_frm_ctrl(uint32_t out[2]);

/* Средняя яркость кадра (ycmean). Порядок обязателен: open, затем get —
 * get отказывает, пока режим не открыт. Сток зовёт get регулярно. */
int vpss_open_ycmean(void);
void vpss_close_ycmean(void);
int vpss_get_ycmean(uint32_t out[7]);

/*
 * Графический слой (GOSD, у вендора «logo»): VPU сам подмешивает картинку из
 * памяти в выходной кадр канала, поэтому она попадает во всё, что из канала
 * берут — и в H.264, и в JPEG. Слоёв четыре на весь VPU (idx 0..3), каждый
 * привязан к одному каналу. Разбор — шапка vpss_set_chn_gosd в vpss_core.c.
 */
struct vpss_gosd {
	uint32_t enable;
	uint32_t paddr;		/* физадрес картинки (libvmm) */
	uint32_t width, height;	/* точек */
	uint32_t x, y;		/* в кадре канала; железо берёт чётные */
	uint32_t bpp;		/* 0 или 16 — ARGB1555; 1, 2, 4 — индексы палитры */
};
/* Байт в строке картинки: при 16 битах — width * 2 с выравниванием на 8. */
uint32_t vpss_gosd_stride(uint32_t width, uint32_t bpp);
int vpss_set_chn_gosd(unsigned chn, unsigned idx, const struct vpss_gosd *g);

/* Палитра слоя: n первых цветов (до 16), остальные — нули. */
int vpss_set_gosd_palette(unsigned chn, unsigned idx, const uint32_t *argb, unsigned n);

/* Свернуть канал: закрыть и выключить. Ошибки игнорируются — это путь выхода. */
void vpss_chn_down(unsigned chn);

#endif /* VPSS_CORE_H */
