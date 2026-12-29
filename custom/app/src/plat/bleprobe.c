/*
 * bleprobe.c — is BLE in atbm603x alive: HCI commands and a 5 s passive scan for nearby devices.
 *
 *   custom/tools/build.sh bleprobe
 *   ssh st426 'cat > /tmp/bleprobe; chmod +x /tmp/bleprobe' < custom/app/out/build/bleprobe
 *
 * Needs the atbm603x_comb_wifi module with wifi_bt_comb=1. There is no BlueZ or hci0 here: the driver exposes HCI via
 * /dev/atbm_ioctl. The ioctl numbers are from ieee8021_ble_operations_default_ioctl in the module. The buffer of all three
 * must be 2048 bytes: the driver copies it in full.
 *   TX:   u16 length, then an HCI packet (01 = command, opcode, length, data)
 *   read: 7 bytes of driver header, then an HCI packet (04 = event); returns 515 bytes, the tail is garbage
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <time.h>
#include <sys/ioctl.h>
#define BLE_START 0x40047900
#define BLE_STOP  0x40047901
#define BLE_TX    0x40047905
static int fd;
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static void rx(double sec,int max){
    double e=now()+sec; int n=0; uint8_t b[2048];
    while(now()<e && n<max){
        struct pollfd p={fd,POLLIN,0}; int r=poll(&p,1,200);
        if(r<=0) continue;
        int l=read(fd,b,sizeof b);
        if(l<=0){printf("  read %d: %s\n",l,strerror(errno));usleep(100000);continue;}
        printf("  rx %d:",l); for(int i=0;i<l&&i<48;i++)printf(" %02x",b[i]); puts(""); n++;
    }
    if(!n) puts("  ответа нет");
}
static void cmd(const char*nm,uint16_t op,const uint8_t*d,int l,double sec,int max){
    uint8_t b[2050]={0}; uint16_t len=4+l; memcpy(b,&len,2);
    b[2]=1;b[3]=op;b[4]=op>>8;b[5]=l; if(l)memcpy(b+6,d,l);
    printf("%s\n",nm); if(ioctl(fd,BLE_TX,b)<0)printf("  ioctl: %s\n",strerror(errno)); rx(sec,max);
}
int main(void){
    uint8_t z[2048]={0}; setbuf(stdout,0);
    fd=open("/dev/atbm_ioctl",O_RDWR); if(fd<0){perror("open");return 1;}
    printf("start %d\n",ioctl(fd,BLE_START,z)); rx(0.5,5);
    cmd("reset",0x0c03,0,0,1,1);
    cmd("version",0x1001,0,0,1,1);
    cmd("bdaddr",0x1009,0,0,1,1);
    cmd("le features",0x2003,0,0,1,1);
    uint8_t em[8]={0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x3f}; cmd("event mask",0x0c01,em,8,1,1);
    uint8_t lm[8]={0x1f}; cmd("le event mask",0x2001,lm,8,1,1);
    uint8_t sp[7]={0,0xa0,0,0x50,0,0,0}; cmd("scan params",0x200b,sp,7,1,1);
    uint8_t on[2]={1,1}; cmd("scan on",0x200c,on,2,5,8);
    uint8_t off[2]={0,0}; cmd("scan off",0x200c,off,2,1,3);
    printf("stop %d\n",ioctl(fd,BLE_STOP,z)); close(fd); return 0;
}
