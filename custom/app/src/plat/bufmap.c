/* Что именно нужно ISP: читаем число буферов и размеры модулей у самой библиотеки.
 *
 * Buffer_TotalSizeCacluate считает итог как сумму произведений:
 *   итог = Σ (число_буферов[i] * размер_модуля[i]) + поправки от полей isp_core
 * где числа даёт Buffer_GetBufferNum (16 слов), а размеры лежат в экспортированной
 * таблице core_size (72 байта). Обе доступны по имени — значит раскладку можно построить
 * точно, а не делить блок наугад, как в первом заходе isp_alloc_shim.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

extern void Buffer_GetBufferNum(void *desc);
extern uint32_t core_size[];          /* таблица размеров модулей, 72 байта = 18 слов */
extern int API_ISP_MemInit(uint32_t w, uint32_t h);
extern int FH_SYS_Init_Pre(void);
extern int FH_SYS_Init(void);

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("== раскладка буферов ISP: спрашиваем у самой библиотеки\n\n");

    /* Таблицу размеров наполняет Buffer_ModuleBufferSizeCacluate внутри MemInit, так что
     * сперва штатная инициализация — иначе прочитаем нули. */
    if (FH_SYS_Init_Pre() != 0 || FH_SYS_Init() != 0) {
        printf("FH_SYS_Init не прошла\n");
        return 1;
    }
    const int rc = API_ISP_MemInit(1920, 1080);
    printf("API_ISP_MemInit(1920,1080) = %d\n\n", rc);

    uint32_t nums[16];
    memset(nums, 0, sizeof nums);
    Buffer_GetBufferNum(nums);

    printf("число буферов по модулям (Buffer_GetBufferNum):\n");
    for (unsigned i = 0; i < 16; i++)
        printf("  [%2u] %u\n", i, nums[i]);

    printf("\nразмеры модулей (core_size):\n");
    uint64_t total = 0;
    for (unsigned i = 0; i < 18; i++) {
        printf("  [%2u] %10u", i, core_size[i]);
        if (i < 16) {
            const uint64_t part = (uint64_t)nums[i] * core_size[i];
            total += part;
            printf("  x%u = %llu", nums[i], (unsigned long long)part);
        }
        printf("\n");
    }

    printf("\nсумма произведений: %llu байт = %llu КиБ\n",
           (unsigned long long)total, (unsigned long long)total / 1024);
    printf("эталон стока:       3088384 байт = 3016 КиБ\n");
    printf("разница:            %lld байт\n",
           (long long)total - 3088384LL);
    return 0;
}
