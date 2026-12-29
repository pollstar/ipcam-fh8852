[English](README.md) | **Русский**

# Заголовки SDK Fullhan FH8852V200

**Это не наш код.** Скопировано как есть из
[OpenIPC/openfullhan](https://github.com/OpenIPC/openfullhan), `libraries/include/fh8852v200/`
(репозиторий под GPL-3.0; сами заголовки — вендорские, из SDK
`FH885XV200_IPC_V1.1.0_20210716` + FP13). Забрано 2026-12-20.

Лежит здесь, чтобы сборка не зависела от сети и от того, доживёт ли тот репозиторий.
Править не нужно: при обновлении — перекачать целиком.

```
dsp/fh_common.h       базовые типы и коды ошибок всего API
types/type_def.h      FH_UINT32, FH_SINT32, FH_VOID, FH_ADDR ...
types/api_common.h    FH_VOID-обёртки
types/bufCtrl.h
isp/isp_api.h         прототипы API_ISP_* (205 функций в libisp.so)
isp/isp_common.h      структуры ISP, в том числе ISP_VI_ATTR_S
isp/isp_enum.h        перечисления ISP
isp/isp_sensor_if.h   таблица методов драйвера сенсора
isp/fh_defs.h, isp/isp_func_def.h
```

Чего здесь **нет**: структур `FH_VPSS_*` и `FH_VENC_*` — `openfullhan` про сенсоры и ISP,
MPP в него не входит. Их добирать из не стрипленных `.so` OpenIPC и из стокового `ipcam`;
разбор — [`../doc/fullhan-api.md`](../doc/fullhan-api.ru.md).

Комментарии в заголовках — на китайском, как у вендора. Диапазоны полей размечены как
`| [0~0xffff]`, это оригинальная нотация SDK и она полезна: по ней видно разрядность полей.
