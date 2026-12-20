# API Fullhan FH8852: что известно и откуда

## Положение дел

Своих `.so` у камеры нет: в `appfs` нет ни одной, весь MPP статически влинкован в стоковый
`ipcam` (5.9 МБ после распаковки `ipcam.lzma`). Имена функций сохранились строками, поэтому
**состав API известен точно, а сигнатуры и структуры добираются из OpenIPC** (см. ниже).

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

## Что нашлось в OpenIPC (проверено 2026-12-20)

Вендорский тарболл SDK публично не выложен, но **OpenIPC держит готовые бинарники прямо
в репозитории** — скачивать неоткуда, они закоммичены:
[`OpenIPC/firmware`, `general/package/fullhan-osdrv-fh8852v200/files/`](https://github.com/OpenIPC/firmware/tree/master/general/package/fullhan-osdrv-fh8852v200).
В `.mk` пусто и в `SITE`, и в `VERSION` — пакет просто ставит свои `files/`.

```
files/lib/      19 .so: libvmm, libisp, libispcore, libdsp, libadvapi{,_isp,_osd,_md,_smartir},
                libacw_mpi, libivs, libmipi, libaf, libdci, libaudio_codec, libdbi,
                libi2s_mpi, libfh_crypto_api, libhd_rpc
files/kmod/     9 .ko: media_process, isp, enc, jpeg, vpu, bgm, vmm, xbus_rpc, media_process_no_sc
files/firmware/ rtthread_arc_FH885xV200.bin (прошивка сопроцессора ARC)
files/script/   load_fullhan
```

**Покрытие нашего списка: 243 имени из 282.** По модулям:

| | есть | нет |
|---|---|---|
| `FH_VPSS_*` | 79 | 2 |
| `FH_VENC_*` | 50 | 7 |
| `FH_BGM_*` | **33** | 0 |
| `FH_AC_*` | 37 | 6 |
| `FH_SYS_*` | 34 | 6 |
| `FH_NNA_*` | 0 | **15** |

То есть весь видеотракт и детекция движения покрыты, NPU — нет совсем (его API, видимо,
в отдельном пакете вендора).

### Две оговорки, из-за которых слинковаться «как есть» не выйдет

1. **Float ABI не тот.** Их `.so` собраны **soft-float**, а наш rootfs и `ipcam` —
   **hard-float** (VFPv4 + NEON):

   ```
   libvmm.so     Version5 EABI soft-float
   ipcam (наш)   Version5 EABI hard-float
   ```

   Смешивать нельзя: при вызове функции с плавающей точкой аргументы поедут не в тех
   регистрах. Варианты: собирать своё приложение soft-float целиком (и тогда забыть про
   стоковые `libstdc++`/`libc` камеры), либо брать из этих `.so` только знание сигнатур,
   а вызывать свой код через стоковые механизмы.

2. **`.ko` не загрузятся.** Их модули — `4.9.129 mod_unload ARMv6 p2v8`, наши —
   `4.9.129 preempt mod_unload ARMv7 p2v8`. Vermagic должен совпадать байт в байт.
   Это не беда: рабочие модули у нас уже есть, свои, из стокового `appfs`.

Вывод: **ценность этих файлов — не в линковке, а в сигнатурах.** Библиотеки не стриплены
(`not stripped`, часть с `debug_info`), так что из них восстанавливаются прототипы и смещения
полей, которые иначе пришлось бы выковыривать из `ipcam`.

### Заголовки — [`OpenIPC/openfullhan`](https://github.com/OpenIPC/openfullhan)

Оттуда взяты настоящие заголовки SDK (ветка `master`, `libraries/include/fh8852v200/`),
скопированы в [`../sdk/include/`](../sdk/include/):

```
dsp/fh_common.h       базовые типы и коды ошибок всего API
types/type_def.h      FH_UINT32, FH_SINT32, FH_VOID, FH_ADDR ...
types/api_common.h, types/bufCtrl.h
isp/isp_api.h         83 КБ: прототипы API_ISP_* (205 функций экспортирует libisp.so)
isp/isp_common.h      83 КБ: структуры ISP, в т.ч. ISP_VI_ATTR_S
isp/isp_enum.h, isp/fh_defs.h, isp/isp_func_def.h
isp/isp_sensor_if.h   таблица методов драйвера сенсора
```

Проверено: компилируются хостовым `cc`, типы доступны.

Что это даёт сразу:

* **Коды ошибок** всего API (`RETURN_OK`, `PARAM_ERR` = −1005, `NOT_SUPPORT` = −1013, …) —
  значит возвраты `FH_*` можно осмысленно разбирать.
* **Пределы**: `MAX_ENC_CHANNO` 8, `MAX_VPU_CHANNO` 4, `MAX_MASK_AREA` 8, `MAX_OSD_LINE` 8 —
  прямо отвечает на вопросы про маски приватности и OSD (`hal_overlay`).
* **Базовые типы**, из которых сложены структуры VPSS/VENC: `FH_SIZE`, `FH_AREA`, `FH_POINT`,
  `FH_MEM_INFO`, `FH_FRAMERATE`, `FH_YC_COLOR`, `FH_ROTATE_OPS` (поворот 0/90/180/270 —
  пригодится: сток пишет `img_mirror=1`, `img_flip=1`), `FH_VPU_VO_MODE` (форматы кадра:
  NV12, Tile 192/224/256, RGB888, YUYV).
* **`ISP_VI_ATTR_S`** — ровно то, что нужно `hal_vi_start`, с диапазонами каждого поля:
  `u16WndWidth/Height` (кадр сенсора), `u16InputWidth/Height`, `u16OffsetX/Y` (кроп),
  `u16PicWidth/Height` (обработанный кадр), `u16FrameRate`, `enBayerType`.
* **`isp_sensor_if.h`** — таблица методов драйвера сенсора (`init`, `reset`, `get_vi_attr`,
  `set_sns_reg`/`get_sns_reg`, `set_sns_intt`, `set_sns_gain`, `set_flipmirror`, …). Это
  интерфейс, который реализует наш `cv2003_mipi_sensor_if`, влинкованный в `ipcam`; его
  регистровые таблицы уже сняты в [`../../sensor/cv2003_regs.txt`](../../sensor/cv2003_regs.txt).

Чего в заголовках **нет**: VPSS и VENC. `openfullhan` — это про сенсоры и ISP, MPP туда не
входит. Структуры `FH_VPSS_*`/`FH_VENC_*` придётся добирать из `libadvapi*.so` / `libdsp.so`
(не стриплены) и из `ipcam`.

## Чего всё ещё не хватает

- **Структуры VPSS и VENC** — в заголовках OpenIPC их нет (см. выше). Это главное.
- **API NPU** (`FH_NNA_*`, 15 имён) — ни в библиотеках, ни в заголовках.

Закрыто 2026-12-20:

- **Тулчейн** — есть готовый у OpenIPC, ровно под эту плату, gcc 13.3.0 + musl, 97 МБ:
  `https://github.com/openipc/firmware/releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz`
  → `arm-openipc-linux-musleabi_sdk-buildroot/`. Вендорский
  `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` нужен теперь только для модулей ядра.
  Запускать в контейнере `openipc-build:24.04`: тулчейну нужен GLIBC 2.38.
- **Float ABI** — выбора нет: все 19 библиотек `soft-float`, `Tag_CPU_name: "ARM v4T"`;
  стоковый `ipcam` hard-float (VFPv4/NEON), но MPP в нём влинкован статически, так что
  стоковые `.so` API всё равно не дают. Линкер смешение не допускает
  (`uses VFP register arguments, <obj> does not`), multilib в тулчейне нет.
  Значит: приложение собирается **soft-float целиком**, libc — musl из тулчейна, от стокового
  rootfs оно не зависит. Отсюда вопрос «не ставить ли OpenIPC целиком» — решать до того,
  как написан весь видеотракт.

## Порядок работы на том, что есть

1. `FH_SYS_*` — память и инициализация. Самая обеспеченная часть: `libvmm.so` экспортирует
   их напрямую (`FH_SYS_VmmAlloc`, `FH_SYS_Mmap`, `FH_SYS_VmmGetPaddr_ByVaddr`, …),
   коды ошибок и типы — из заголовков. Карта `mmz` известна (README → «Карта памяти»).
2. ISP и сенсор — заголовки полные (`isp_api.h`, `isp_common.h`, `isp_sensor_if.h`),
   регистровые таблицы cv2003 сняты.
3. VPSS → VENC — здесь структуры восстанавливать из `.so` и `ipcam`. Это и есть основная
   оставшаяся работа; `FH_BGM_*` (движение) покрыт полностью и пойдёт следом почти даром.

## Замечание по модулям ядра

`bgm.ko` (детекция движения) лежит в `appfs/driver/`, но `load_driver.sh` его **не грузит**,
хотя `ipcam` его ищет (`check_bgm_device`). При `FEAT_MOTION=1` его грузит наш `config/init`.

Прочие модули грузятся стоком в порядке зависимостей — см. README, «Стоковые модули ядра».
Пересобирать их нельзя: `media_process`, `isp`, `enc`, `jpeg`, `nna`, `bgm` — Proprietary.
Любопытно, что у OpenIPC есть `vpu.ko` и `media_process_no_sc.ko`, которых в нашем стоке нет.
