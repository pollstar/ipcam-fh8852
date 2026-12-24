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
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#include "isp_ae.h"
#include "isp_core.h"
#include "isp_sensor.h"

/* Буфер статистики: регистр 0x0524 держит физический адрес блока, который
 * железо заполняет каждый кадр. Указатель перебирает два значения — кольцо
 * из двух буферов, — поэтому его надо перечитывать перед каждым замером.
 *
 * Раскладка блока (разобрана замерами, см. fullhan-api.md): 64 блока сетки
 * 8x8, на каждый по ЧЕТЫРЕ 32-битных слова:
 *     слово0  сумма яркости по блоку
 *     слово1  число пикселей в блоке (480)
 *     слово2  минимум по блоку
 *     слово3  максимум по блоку
 */
#define REG_STAT_PTR	0x0524u
#define STAT_BLOCKS	64
#define STAT_WORDS	(STAT_BLOCKS * 4)
#define STAT_BLOCK_PX	480u	/* пикселей в блоке; опознаёт начало записи */

/* Пределы сенсора cv2003. Выдержка задаётся в полустроках и считается от
 * высоты кадра: половина строк кадра равна frame_h*2 = 2700. В регистре
 * лежит ОСТАТОК (exp = half_lines - 2*intt), поэтому прикладной предел —
 * по intt, а не по содержимому регистра. */
#define INTT_MIN	2u
#define INTT_MAX	1340u		/* почти полный кадр */

/* Усиление в формате U.6: 64 = 1.0x, 2048 = 32.0x. */
#define GAIN_MIN	64u
#define GAIN_MAX	2048u

/* Целевая яркость в единицах статистики (0..255 по блоку).
 * 108 — примерно 42% шкалы: классическая цель для серого мира. */
#define TARGET_DEFAULT	108u

/* Зона нечувствительности: пока ошибка меньше, ничего не трогаем. Без неё
 * регулятор колеблется на шуме измерения. */
#define DEADBAND	4

/* Доля ошибки, отрабатываемая за один шаг (в сотых). Полный шаг даёт
 * раскачку: измерение отстаёт от действия на кадр-другой. */
#define STEP_NUM	40
#define STEP_DEN	100

struct ae_state {
	int		memfd;
	unsigned	target;		/* целевая яркость */
	unsigned	intt;		/* текущая выдержка (строки) */
	unsigned	gain;		/* текущее усиление U.6 */
	int		settled;	/* сколько шагов подряд в зоне */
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
 * Возвращает яркость 0..255 или -1, если статистика не готова.
 *
 * Гамма-замер по образцу стока: сумма квадратов блочных средних, затем
 * корень. Квадрат придаёт больший вес светлым блокам ровно настолько,
 * чтобы корень вернул результат обратно в линейную шкалу, но пересвет при
 * этом виден раньше, чем по простому среднему.
 */
static int measure_luma(void)
{
	uint32_t ptr, page;
	uint32_t *m;
	uint64_t acc = 0;
	unsigned used = 0;
	unsigned i;
	unsigned off;
	int found = -1;

	ptr = isp_core_read(REG_STAT_PTR);
	if (ptr == 0) {
		static int said;
		if (!said++)
			fprintf(stderr, "ae: указатель статистики нулевой\n");
		return -1;
	}

	/* Страницу берём из указателя, а вот СМЕЩЕНИЕ в ней искать надо.
	 *
	 * Казалось бы, смещение тоже лежит в указателе — и в спокойном
	 * состоянии так и есть. Но указатель ходит по кольцу из нескольких
	 * буферов, и в момент чтения он нередко показывает на тот, который
	 * железо только начало заполнять: там нули. Замерено на камере —
	 * указатель давал 0xa2580200, а готовые данные лежали в странице
	 * 0xa258c000 по смещению 0x2c8.
	 *
	 * Поэтому отображаем страницу целиком и ищем в ней начало записи по
	 * опознавательному признаку: во ВТОРОМ слове каждого блока лежит
	 * число пикселей в блоке, и оно постоянно — 480 (0x1e0). Четыре
	 * подряд блока с этим значением — достоверное начало. */
	page = ptr & ~0xfffu;

	m = mmap(NULL, 0x2000, PROT_READ, MAP_SHARED, ae.memfd, page);
	if (m == MAP_FAILED) {
		static int said;
		if (!said++)
			fprintf(stderr, "ae: mmap 0x%08x не прошёл\n", page);
		return -1;
	}

	for (off = 0; off + STAT_WORDS * 4 <= 0x2000; off += 4) {
		const uint32_t *w = (const uint32_t *)((const char *)m + off);

		if (w[1] == STAT_BLOCK_PX && w[5] == STAT_BLOCK_PX &&
		    w[9] == STAT_BLOCK_PX && w[13] == STAT_BLOCK_PX) {
			found = (int)off;
			break;
		}
	}

	if (found < 0) {
		static int said;
		if (!said++)
			fprintf(stderr, "ae: в странице 0x%08x нет готовой "
				"статистики\n", page);
		munmap(m, 0x2000);
		return -1;
	}

	{
		const uint32_t *w =
			(const uint32_t *)((const char *)m + (unsigned)found);

		for (i = 0; i < STAT_BLOCKS; i++) {
			uint32_t sum = w[i * 4];
			uint32_t px = w[i * 4 + 1];
			uint32_t mean;

			if (px == 0)
				continue;	/* блок не заполнен */
			mean = sum / px;
			if (mean > 255)
				mean = 255;
			acc += (uint64_t)mean * mean;
			used++;
		}
	}

	munmap(m, 0x2000);

	if (used == 0)
		return -1;

	return (int)isqrt_u32((uint32_t)(acc / used));
}

int isp_ae_init(unsigned target)
{
	memset(&ae, 0, sizeof(ae));

	ae.memfd = open("/dev/mem", O_RDWR | O_SYNC);
	if (ae.memfd < 0) {
		fprintf(stderr, "ae: /dev/mem не открыт\n");
		return -1;
	}

	ae.target = target ? target : TARGET_DEFAULT;

	/* Начальное положение: минимальная выдержка и минимальное усиление.
	 * Идти снизу вверх безопаснее, чем сверху вниз: при старте в ярко
	 * освещённой сцене регулятор не ослепляет кадр первым же шагом. */
	ae.intt = INTT_MIN;
	ae.gain = GAIN_MIN;

	if (cv2003_exposure_lines(ae.intt) != 0) {
		fprintf(stderr, "ae: начальная выдержка не задана\n");
		close(ae.memfd);
		ae.memfd = -1;
		return -1;
	}
	if (cv2003_gain_u6(ae.gain) != 0) {
		fprintf(stderr, "ae: начальное усиление не задано\n");
		close(ae.memfd);
		ae.memfd = -1;
		return -1;
	}

	printf("ae: запуск, цель %u, выдержка %u, усиление %u/64\n",
	       ae.target, ae.intt, ae.gain);
	return 0;
}

void isp_ae_close(void)
{
	if (ae.memfd >= 0)
		close(ae.memfd);
	ae.memfd = -1;
}

/*
 * Один шаг регулятора. Зовётся раз в несколько кадров: измерение отстаёт
 * от действия, и частые шаги дают раскачку.
 *
 * Порядок приоритетов взят у стока (updateAeStatus): сперва выдержка, и
 * только когда она упёрлась в предел — усиление. Выдержка не добавляет
 * шума, усиление добавляет, поэтому усиление — крайнее средство.
 */
int isp_ae_step(struct isp_ae_info *info)
{
	int luma;
	int err;
	int changed = 0;

	if (ae.memfd < 0)
		return -1;

	luma = measure_luma();
	if (luma < 0)
		return -1;

	ae.steps++;
	err = (int)ae.target - luma;

	if (info) {
		info->luma = (unsigned)luma;
		info->target = ae.target;
		info->intt = ae.intt;
		info->gain = ae.gain;
		info->settled = ae.settled;
	}

	if (err > -DEADBAND && err < DEADBAND) {
		if (ae.settled < 1000)
			ae.settled++;
		return 0;
	}
	ae.settled = 0;

	if (err > 0) {
		/* Темно: сперва удлиняем выдержку, потом поднимаем усиление. */
		if (ae.intt < INTT_MAX) {
			/* Шаг пропорционален ошибке в долях от цели: при
			 * большой ошибке идём размашисто, у цели — мелко. */
			unsigned d = (unsigned)err * ae.intt * STEP_NUM
				   / (STEP_DEN * (ae.target ? ae.target : 1));
			if (d == 0)
				d = 1;
			ae.intt += d;
			if (ae.intt > INTT_MAX)
				ae.intt = INTT_MAX;
			changed = 1;
		} else if (ae.gain < GAIN_MAX) {
			unsigned d = (unsigned)err * ae.gain * STEP_NUM
				   / (STEP_DEN * (ae.target ? ae.target : 1));
			if (d == 0)
				d = 1;
			ae.gain += d;
			if (ae.gain > GAIN_MAX)
				ae.gain = GAIN_MAX;
			changed = 2;
		}
	} else {
		/* Светло: обратный порядок — сперва снимаем усиление, потом
		 * укорачиваем выдержку. Так шум уходит раньше смаза. */
		int mag = -err;

		if (ae.gain > GAIN_MIN) {
			unsigned d = (unsigned)mag * ae.gain * STEP_NUM
				   / (STEP_DEN * (ae.target ? ae.target : 1));
			if (d == 0)
				d = 1;
			if (d >= ae.gain - GAIN_MIN)
				ae.gain = GAIN_MIN;
			else
				ae.gain -= d;
			changed = 2;
		} else if (ae.intt > INTT_MIN) {
			unsigned d = (unsigned)mag * ae.intt * STEP_NUM
				   / (STEP_DEN * (ae.target ? ae.target : 1));
			if (d == 0)
				d = 1;
			if (d >= ae.intt - INTT_MIN)
				ae.intt = INTT_MIN;
			else
				ae.intt -= d;
			changed = 1;
		}
	}

	/* Применяем ТОЛЬКО то, что изменилось. Каждая запись в сенсор
	 * перезапускает поток (стоп-запись-пуск), а это стоит кадра: лишние
	 * записи дают рваную картинку. */
	if (changed == 1) {
		if (cv2003_exposure_lines(ae.intt) != 0)
			return -1;
	} else if (changed == 2) {
		if (cv2003_gain_u6(ae.gain) != 0)
			return -1;
	}

	if (info) {
		info->intt = ae.intt;
		info->gain = ae.gain;
	}
	return changed;
}
