# custom/ — свои исходники для закрепления в прошивке

## Механизм автозапуска (хук в appfs)

Штатные `rcS` (initramfs) и `run.sh` (squashfs appfs) — read-only между
перезагрузками; записываемый только раздел **config** (jffs2, `mtdblock3`).
Поэтому точку автозапуска врезаем **один раз** в `run.sh` пересобранного
squashfs, а сам запускаемый код держим в config и правим без перепрошивки.

Врезка в `run.sh` (перед `if [ -f ${configdir}/debug ]`):

```sh
if [ -x ${configdir}/init ] ; then
    ${configdir}/init &
fi
```

То есть при каждой штатной загрузке `run.sh` выполняет `/tmp/etc/config/init`,
если он есть и исполняемый. Дальше свой код меняется правкой этого файла по
telnet — пересобирать appfs не нужно.

Полная цепочка загрузки:

```
Питание → U-Boot → ядро (initramfs) → rcS → mount appfs (mtdblock2)
  → run.sh → telnetd:2360 → [ХУК] config/init → debug → exit (ipcam не стартует)
```

## config-init.sh → /tmp/etc/config/init

Закрепляемый скрипт. Что делает:

1. Подменяет хеш root в `/etc/shadow` (initramfs в RAM) на свой `$6$`-хеш —
   даёт известный пароль для telnet. `telnetd` в `run.sh` стартует до хука,
   поэтому хук его перезапускает, чтобы тот подхватил новый `/etc/shadow`.
2. Место под собственный код (запуск своего приложения и т.п.).

**Пароль в git не хранится** — в `config-init.sh` на месте хеша плейсхолдер
`$6$SALT$<...>`. Сгенерировать реальный хеш и подставить:

```sh
python3 -c "import crypt; print(crypt.crypt('ВАШ_ПАРОЛЬ', crypt.mksalt(crypt.METHOD_SHA512)))"
```

Целевой crypt (uClibc 0.9.33.2) поддерживает `$6$` (SHA-512) — стоковый хеш
root тоже `$6$`.

## Пересборка appfs (squashfs)

Параметры совпадают со стоком: `-comp xz -b 65536`. Образ влезает в раздел
appfs (0x4f0000 = 5177344 б):

```sh
mksquashfs <дерево-appfs> appfs_new.bin -comp xz -b 65536 -noappend -all-root
```

Запись из U-Boot (appfs @ 0x280000 во флеше):

```
tftp 0xa1000000 appfs_new.bin
crc32 0xa1000000 $filesize        # сверить с хостовым zlib.crc32
sf probe 0
sf erase  0x280000 0x4a0000       # размер округлён вверх до eraseblock 64K
sf write  0xa1000000 0x280000 $filesize
sf read   0xa2000000 0x280000 $filesize   # обратная проверка
crc32 0xa2000000 $filesize
```

Откат — полный дамп `dump/full.bin` (в git не идёт, `dump/` в `.gitignore`).
