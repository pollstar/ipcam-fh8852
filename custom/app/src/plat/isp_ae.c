/*
 * Автоэкспозиция поверх своего ISP.
 *
 * Зачем свой регулятор. Стоковый AE — большой алгоритм: взвешенный замер
 * по зонам в трёх режимах (ae_metering, 0x35c594), таблицы весов, очередь
 * синхронизации (putAeSyncQueue/getAeSyncQueue), маршруты EV, гистограмма.
 * Воспроизводить его целиком не нужно: для рабочей камеры достаточно
 * устойчивого регулятора на том же измерении, которое делает железо.
 *
 * Что взято у стока (разбор isp_core_ae_awb_run, 0x355d2c):
 *
 *   ioctl -> stat_update -> isp_core_set_stat_ready -> ae_run -> Awb_Ctrl
 *
 * а внутри ae_run (0x35bdf0) порядок такой (updateAeStatus, 0x367b9c):
 *
 *   целевая яркость  = [ядро+0x28] >> 4   (updateTarLuma)
 *   текущая яркость  = [ядро+0x24] >> 4   (updateCurrLuma)
 *   ошибка           = [0x28] - [0x24]    (updateErrLuma)
 *   далее обновляются выдержка, усиления, EV
 *
 * То есть сток ведёт пропорциональный регулятор по разности целевой и
 * измеренной яркости. Здесь делается то же самое, но яркость берётся прямо
 * из буфера статистики ISP, который мы и так читаем.
 *
 * Ещё одна деталь стока, важная для поведения: в ae_metering яркость
 * получается как КОРЕНЬ из взвешенной суммы, сдвинутой на 12 бит
 * (lsl #12 -> ae_isqrt, 0x35d308). Это гамма-замер: он сжимает верх шкалы
 * и не даёт одному ярко засвеченному углу утянуть всю экспозицию. Здесь
 * применяется тот же приём.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "isp_ae.h"
#include "isp_sensor.h"
#include "isp_stat.h"

/* Предел выдержки cv2003 в строках; кадр — 1350. */
#define INTT_MIN	2u
#define INTT_MAX	1340u		/* почти полный кадр */

/* Лампы мерцают с частотой 100 Гц. Если выдержка не кратна периоду, по кадру
 * идут тёмные полосы. 10 мс — это 337.5 строки (1350 строк при 25 к/с),
 * поэтому выдержка ходит по ступеням 337, 675, 1012 и 1340 (четвёртая
 * обрезана пределом), а между ними добирает усиление. */
#define FLICKER_STEPS	4u
#define FLICKER_LINES(n) ((n) * 675u / 2u)

/* Короче первой ступени — только при сильном пересвете. Полосы и пересвет
 * разом не убрать: лампа в кадре давала на 337 строках яркость 580 при цели 40
 * (белый кадр, ложные цвета), а выдержка под цель — 5 строк, полосы и провал
 * теней (2026-12-26). Поэтому до SHORT_ENTER целей терпим пересвет без полос,
 * дальше укорачиваем, но лишь до SHORT_LUMA целей. Назад — когда и на 337
 * строках выйдет не ярче SHORT_LUMA; зазор между числами держит от скачков. */
#define SHORT_ENTER	3u
#define SHORT_LUMA	2u

/* Усиление в формате U.6: 64 = 1.0x, 2048 = 32.0x. */
#define GAIN_MIN	64u
#define GAIN_MAX	2048u

/* Целевая яркость в единицах статистики. Это линейный сигнал ДО гамм, и
 * шкала шире 255. Замер на камере: 18 -> средняя яркость кадра 74,
 * 34 -> 105, 65 -> 141. */
#define TARGET_DEFAULT	40u

/* Зона нечувствительности в процентах от цели. Входим в узкую, выходим из
 * широкой: каждая запись в сенсор перезапускает поток и стоит кадра. */
#define BAND_ENTER_PCT	6
#define BAND_LEAVE_PCT	15

/* Доля поправки за шаг, в процентах, и предел одного шага, во сколько раз. */
#define STEP_PCT	70
#define STEP_LIMIT	4u

struct ae_state {
	int		on;
	unsigned	target;		/* целевая яркость */
	unsigned	intt;		/* текущая выдержка (строки) */
	unsigned	gain;		/* текущее усиление U.6 */
	int		settled;	/* сколько шагов подряд в зоне */
	int		short_mode;	/* сильный пересвет: выдержка короче 10 мс */
	unsigned long	steps;
};

static struct ae_state ae;

/*
 * Целое квадратное извлечение, как ae_isqrt у стока (0x35d308): метод
 * Ньютона на целых, без плавающей точки.
 */
static uint32_t isqrt_u32(uint32_t v)
{
	uint32_t x, y;

	if (v == 0)
		return 0;
	x = v;
	y = (x + 1) / 2;
	while (y < x) {
		x = y;
		y = (x + v / x) / 2;
	}
	return x;
}

/*
 * Замер яркости кадра по буферу статистики ISP.
 *
 * Возвращает яркость (линейную, может быть больше 255) или -1, если
 * статистика не готова.
 *
 * Гамма-замер по образцу стока: сумма квадратов блочных средних, затем
 * корень. Квадрат придаёт больший вес светлым блокам, поэтому пересвет
 * виден раньше, чем по простому среднему.
 */
static int measure_luma(void)
{
	static struct isp_stat st;
	uint64_t acc = 0;
	unsigned p, i;

	if (isp_stat_read(&st) < 0)
		return -1;

	/* Все четыре канала: у зелёного выходит двойной вес. */
	for (p = 0; p < STAT_PLANES; p++) {
		for (i = 0; i < STAT_CELLS; i++) {
			uint32_t mean = st.sum[p][i] / STAT_CELL_PX;

			acc += (uint64_t)mean * mean;
		}
	}
	return (int)isqrt_u32((uint32_t)(acc / (STAT_PLANES * STAT_CELLS)));
}

/*
 * Разложить экспозицию (строки * усиление U.6) на выдержку и усиление.
 * Сперва самая длинная ступень 10 мс, которая помещается, остаток —
 * усилением: выдержка не добавляет шума, усиление добавляет. Меньше первой
 * ступени — только в коротком режиме.
 */
static void split_exposure(uint32_t ev, unsigned *intt, unsigned *gain)
{
	unsigned n, lines = FLICKER_LINES(1);

	if (ae.short_mode) {
		*intt = ev / GAIN_MIN;
		if (*intt < INTT_MIN)
			*intt = INTT_MIN;
		if (*intt > lines)
			*intt = lines;
		*gain = GAIN_MIN;
		return;
	}

	for (n = FLICKER_STEPS; n > 1; n--) {
		unsigned l = FLICKER_LINES(n);

		if (l > INTT_MAX)
			l = INTT_MAX;
		if (ev >= l * GAIN_MIN) {
			lines = l;
			break;
		}
	}

	*intt = lines;
	*gain = ev / lines;
	if (*gain < GAIN_MIN)
		*gain = GAIN_MIN;
	if (*gain > GAIN_MAX)
		*gain = GAIN_MAX;
}

int isp_ae_init(unsigned target)
{
	memset(&ae, 0, sizeof(ae));

	ae.target = target ? target : TARGET_DEFAULT;

	/* Начинаем с первой ступени 10 мс без усиления: она подходит для
	 * обычного света в комнате, и сойтись от неё можно за несколько шагов. */
	ae.intt = FLICKER_LINES(1);
	ae.gain = GAIN_MIN;

	if (cv2003_exposure_lines(ae.intt) != 0) {
		fprintf(stderr, "ae: начальная выдержка не задана\n");
		return -1;
	}
	if (cv2003_gain_u6(ae.gain) != 0) {
		fprintf(stderr, "ae: начальное усиление не задано\n");
		return -1;
	}

	ae.on = 1;
	printf("ae: запуск, цель %u, выдержка %u, усиление %u/64\n",
	       ae.target, ae.intt, ae.gain);
	return 0;
}

void isp_ae_close(void)
{
	ae.on = 0;
}

/*
 * Выбрать режим и вернуть цель для него. need — экспозиция, при которой
 * яркость равна обычной цели.
 */
void isp_ae_set_target(unsigned target)
{
	ae.target = target ? target : TARGET_DEFAULT;
}

static unsigned pick_target(uint32_t need)
{
	const uint32_t first = FLICKER_LINES(1) * GAIN_MIN;

	if (ae.short_mode ? need >= first / SHORT_LUMA :
			    need < first / SHORT_ENTER) {
		ae.short_mode = !ae.short_mode;
		ae.settled = 0;
	}
	return ae.short_mode ? ae.target * SHORT_LUMA : ae.target;
}

/*
 * Один шаг регулятора. Зовётся раз в несколько кадров: измерение отстаёт
 * от действия, и частые шаги дают раскачку.
 *
 * Замер линейный, поэтому нужная экспозиция получается умножением на
 * цель/яркость, без подбора.
 */
int isp_ae_step(struct isp_ae_info *info)
{
	int luma, err, band;
	int changed = 0;
	unsigned intt, gain, target;
	uint32_t ev, want;

	if (!ae.on)
		return -1;

	luma = measure_luma();
	if (luma < 0)
		return -1;

	ae.steps++;

	ev = ae.intt * ae.gain;
	target = pick_target((uint32_t)((uint64_t)ev * ae.target /
					(luma ? luma : 1)));

	if (info) {
		info->luma = (unsigned)luma;
		info->target = target;
		info->intt = ae.intt;
		info->gain = ae.gain;
		info->settled = ae.settled;
	}

	err = abs((int)target - luma);
	band = ae.settled ? BAND_LEAVE_PCT : BAND_ENTER_PCT;
	if (err * 100 <= (int)target * band) {
		if (ae.settled < 1000)
			ae.settled++;
		return 0;
	}
	ae.settled = 0;

	want = (uint32_t)((uint64_t)ev * target / (luma ? luma : 1));
	if (want > ev * STEP_LIMIT)
		want = ev * STEP_LIMIT;
	if (want < ev / STEP_LIMIT)
		want = ev / STEP_LIMIT;
	if (want > ev)
		ev += (want - ev) * STEP_PCT / 100;
	else
		ev -= (ev - want) * STEP_PCT / 100;

	split_exposure(ev, &intt, &gain);

	/* Применяем ТОЛЬКО то, что изменилось. Каждая запись в сенсор
	 * перезапускает поток (стоп-запись-пуск), а это стоит кадра: лишние
	 * записи дают рваную картинку. */
	if (intt != ae.intt) {
		if (cv2003_exposure_lines(intt) != 0)
			return -1;
		ae.intt = intt;
		changed |= 1;
	}
	if (gain != ae.gain) {
		if (cv2003_gain_u6(gain) != 0)
			return -1;
		ae.gain = gain;
		changed |= 2;
	}

	if (info) {
		info->intt = ae.intt;
		info->gain = ae.gain;
	}
	return changed;
}
