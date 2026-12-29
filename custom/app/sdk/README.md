**English** | [Русский](README.ru.md)

# Fullhan FH8852V200 SDK headers

**This is not our code.** Copied as is from
[OpenIPC/openfullhan](https://github.com/OpenIPC/openfullhan), `libraries/include/fh8852v200/`
(a repository under GPL-3.0; the headers themselves are the vendor's, from the SDK
`FH885XV200_IPC_V1.1.0_20210716` + FP13). Fetched 2026-12-20.

It lies here so that the build does not depend on the network or on whether that repository survives.
No need to edit: when updating, download the whole thing again.

```
dsp/fh_common.h       basic types and error codes of the whole API
types/type_def.h      FH_UINT32, FH_SINT32, FH_VOID, FH_ADDR ...
types/api_common.h    FH_VOID wrappers
types/bufCtrl.h
isp/isp_api.h         API_ISP_* prototypes (205 functions in libisp.so)
isp/isp_common.h      ISP structures, including ISP_VI_ATTR_S
isp/isp_enum.h        ISP enumerations
isp/isp_sensor_if.h   sensor driver method table
isp/fh_defs.h, isp/isp_func_def.h
```

What is **not** here: the `FH_VPSS_*` and `FH_VENC_*` structures — `openfullhan` is about sensors and ISP,
MPP is not part of it. They have to be gathered from the non-stripped OpenIPC `.so` files and from the stock `ipcam`;
analysis — [`../doc/fullhan-api.md`](../doc/fullhan-api.md).

The comments in the headers are in Chinese, as the vendor has them. Field ranges are marked as
`| [0~0xffff]`, this is the original SDK notation and it is useful: it shows the bit width of the fields.
