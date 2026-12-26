echo '=== ST426 boot.scr: karta -> svoe ==='
setenv bootargs 'mem=38400K console=ttyS0,115200 mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)'
sf probe 0
sf read 0xa1000000 0x40000 0x240000
fatload mmc 0:1 0xa2000000 uRamdisk_prod
bootm 0xa1000000 0xa2000000
