# API Fullhan FH8852: что известно и откуда

## Положение дел

Линковаться пока не с чем. В `appfs` **нет ни одной `.so`**: весь MPP статически влинкован
в стоковый `ipcam` (5.9 МБ после распаковки `ipcam.lzma`). Имена функций в бинарнике
сохранились в виде строк, поэтому **состав API известен, а сигнатуры и структуры — нет**.

Имена сняты так:

```sh
lzma -dc dump/appfs/bin/ipcam.lzma > /tmp/ipcam
strings -a /tmp/ipcam | grep -oE '\bFH_[A-Z0-9]+_[A-Za-z0-9_]+\b' | sort -u
```

Результат — 282 имени, [`fh_symbols.txt`](fh_symbols.txt):

| Модуль | Имён | Чему соответствует в HAL |
|---|---|---|
| `FH_VPSS_*` | 81 | `hal_video.h` (захват), `hal_motion.h` (`GetBGMData`), OSD и маски |
| `FH_VENC_*` | 57 | `hal_video.h` (кодер) |
| `FH_AC_*` | 43 | `hal_audio.h` |
| `FH_SYS_*` | 40 | `hal_video_init`, видеопамять, привязка блоков |
| `FH_BGM_*` | 33 | `hal_motion.h` |
| `FH_NNA_*` | 15 | `hal_npu.h` |
| прочие | 13 | `FH_ISP_*`, `FH_DSP_*`, `FH_MD_*`, `FH_VMM_*`, `FH_DCI_*`, `FH_ADV_*` |

## Нужный SDK

OpenIPC называет точную версию под эту плату:

* `FH885XV200_IPC_V1.1.0_20210716` + патч `FH885XV200_IPC_V1.1.0.FP13_20211202`
* ядро **4.9.129** — совпадает с vermagic стоковых `.ko` (`4.9.129 preempt mod_unload ARMv7 p2v8`)

Где искать:

* [`fullhan-osdrv-fh8852v200`](https://git.openipc.ru/OpenIPC/firmware/src/branch/master/general/package/fullhan-osdrv-fh8852v200)
  — buildroot-пакет OpenIPC. **Проверить вручную:** `git.openipc.ru` на 2026-12-20 отказывал
  в соединении (ECONNREFUSED 194.58.109.202:443), что качает пакет — неизвестно.
* [OpenIPC/openfullhan](https://github.com/OpenIPC/openfullhan) — только ISP/DSP/MIPI-заголовки
  и исходники двух сенсоров. **MPP там нет**, `FH_VPSS`/`FH_VENC` не встречаются.
* issue #1633 в OpenIPC/firmware — текущее состояние по FH8852V201.
* Публичной ссылки на сам тарболл SDK найти не удалось; версия датирована 2021 годом,
  вероятный источник — поставщик модуля.

Тулчейн: `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` (им собрано стоковое ядро).

## Если SDK не найдётся

Сигнатуры восстанавливаются реверсом `ipcam` — символы функций не вырезаны как строки, вызовы
прослеживаются. Порядок работы в этом случае — снизу вверх, по минимальному тракту:

1. `FH_SYS_Init` / `FH_SYS_Init_Pre` / `FH_SYS_Init_Post`, `FH_SYS_VmmAlloc*` — инициализация
   и видеопамять. Карта `mmz` уже известна (README, «Карта памяти»).
2. `FH_VPSS_SetViAttr`, `FH_VPSS_OpenChn`, `FH_VPSS_SetChnAttr` — захват с cv2003.
   Регистровые таблицы сенсора уже сняты: [`../sensor/cv2003_regs.txt`](../sensor/cv2003_regs.txt).
3. `FH_SYS_BindVpu2Enc`, `FH_VENC_CreateChn`, `FH_VENC_StartRecvPic`,
   `FH_VENC_GetStream_Block`, `FH_VENC_ReleaseStream` — кодер и первый H.264.

Этого набора хватает, чтобы закрыть `hal_video.h` и получить файл на карте. Всё остальное
(`FH_BGM_*`, `FH_NNA_*`, `FH_AC_*`) подключается потом, своим `FEAT_*`, и до тех пор общий код
обходится заглушками.

## Замечание по модулям ядра

`bgm.ko` (детекция движения) лежит в `appfs/driver/`, но `load_driver.sh` его **не грузит**,
хотя `ipcam` его ищет (`check_bgm_device`). При `FEAT_MOTION=1` его грузит наш `config/init`.

Прочие модули грузятся стоком в порядке зависимостей — см. README, «Стоковые модули ядра».
Пересобирать их нельзя: `media_process`, `isp`, `enc`, `jpeg`, `nna`, `bgm` — Proprietary,
исходников не будет.
