/* nna_core.h — запуск сети на ускорителе Fullhan (/dev/nna) без вендорских библиотек. */
#ifndef PLAT_NNA_CORE_H
#define PLAT_NNA_CORE_H

#include <stddef.h>
#include <stdint.h>

struct nna_net {                /* из файла модели, заполняет nna_load */
	uint32_t w, h, ch;      /* вход: точек и байт на точку */
	uint32_t type;          /* 1 — persondet */
	uint32_t post_size;     /* байт в результате одного прогона */
	uint32_t post_ofs;      /* смещения выходов в модели отсчитаны от него */
	uint32_t main_size;     /* видеопамять: веса, команды, карты признаков */
	uint32_t post_total;    /* видеопамять: очередь результатов */
	const uint8_t *par;     /* секция 4: параметры разбора выхода, до nna_down */
	uint32_t par_len;
};

int  nna_open(void);                    /* /dev/nna; 0 — открыт */
int  nna_post_bufs(void);               /* настройка драйвера (сток берёт её), -1 — ошибка */
int  nna_load(const char *model, struct nna_net *net);  /* разобрать файл; видеопамять не трогает */
int  nna_up(void);                      /* выделить память, залить веса, создать граф */

/* Кадр: phys — физический адрес w*h*ch байт. */
int  nna_submit(uint32_t phys, uint64_t pts);
/* Ждёт результат (драйвер — до 500 тиков, потом сбрасывает блок сам). *out живёт до nna_release. */
int  nna_get(const uint8_t **out);
int  nna_release(void);
void nna_down(void);                    /* видеопамять остаётся за процессом, до следующего nna_up */

#endif
