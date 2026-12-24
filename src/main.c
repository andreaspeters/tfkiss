/* 
   tfkiss: TNC-emulation for Linux
   Copyright (C) 1995-96 by Mark Wahl
   Main procedure (main.c)

   created: Mark Wahl DL4YBG 95/09/17
   updated: Mark Wahl DL4YBG 96/10/05
   updated: Berndt Josef Wulf 99/03/12
   updated: mayer hans, oe1smc - 3.6.1999 
   updated: mayer hans, oe1smc - 10.7.1999
   updated: mayer hans, oe1smc - 15.8.1999
   updated: Berndt Josef Wulf 99/08/26

   Most of the code for AXIP-mode is taken from the axip-package,
   the copyright notice for this code follows below:
 *
 * Copyright 1991, Michael Westerhof, Sun Microsystems, Inc.
 * This software may be freely used, distributed, or modified, providing
 * this header is not removed.
 *

*/
#include <sys/ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <termios.h>
#include <string.h>
#include <sys/time.h>
#include <sys/types.h>
#include <signal.h>
#include <pwd.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/un.h>
#include <netdb.h>
#include "config.h"
 
#ifdef HAVE_ERRNO_H
#include <errno.h>
#endif

#ifdef USE_BLUETOOTH
#include <sys/socket.h>
#include <bluetooth/bluetooth.h>
#include <bluetooth/rfcomm.h>
#endif

#define TFKISS_MAIN
#include <poll.h>
#include <time.h>
#include "all.h"
#include "tf.h"
#include "l2.h"
#include "tfext.h"
#include "kiss.h"
#include "version.h"
#include "pakratt232.h"
#include "tray.h"

//&&& hb9xar
//&&&#undef unsigned

#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/in_systm.h>
#include <netinet/ip.h>
#include <netdb.h>
#include "axip.h"

/* external function declarations */
extern void append_crc_16();
extern void append_crc_rmnc();
extern int check_crc_16();
extern int check_crc_rmnc();

extern void hputs();
extern void hputud();

/*extern int isdigit(); */
extern void l2init();
extern void l2rest();
extern void l2rx();
extern void l2timr();
extern void l2tx();
extern void lx();
extern void lxinit();
extern int read_init_file();

extern void sl2par();

/* local function declarations */
void send_kisscmd();
void dotokiss();

#undef LOOK_OVERRUN

/* memory used for buffers */
#define BUFFERSIZE 327680
/* maximum length of a received frame, The Firmware does not accept more! */
#define MAXFRAMELEN 1+72+256
#define CRCLEN 2
#define MAXKISSLEN MAXFRAMELEN+CRCLEN

extern char tfkiss_errfile[];
extern char tfkiss_socket[];
extern char tfkiss_run_dir[];
extern int kisstype;
extern int kiss_active;
extern int axip_active;
extern int pakratt232_enable;
extern int kam_active;
extern int kam_channel;

extern int debug;
extern int use_terminal;

static void framedata_to_queue(char *buffer,int len);
static void frame_to_l1(char *buffer,int len);

#define HOSTQ_BUFLEN 1024
struct hostqueue {
  int first;
  int last;
  char buffer[HOSTQ_BUFLEN];
  struct hostqueue *next;
};

static struct hostqueue *hostq_root;
static struct hostqueue *hostq_last;
static int hostq_len;

/* Display version and exit */
static void
version(void)
{
  printf("tfkiss %s\n", TFKISS_VERSION);
  exit(0);
}

extern char device[MAXCHAR];
extern int speed;
extern int speedflag;
int use_socket;
extern int use_foreground;
static int terminated;
static int kisslink = -1;   /* -1: link lost, main loop reopens it */
static time_t kisslink_try; /* time of the last attempt to reopen it */
extern char bluetooth_mac[MAXCHAR];
extern int use_bluetooth;
static int sockfd;
static int consockfd;
static int connected;
static struct termios org_termios;
static struct termios wrk_termios;
static struct termios okbd_termios;
static struct termios nkbd_termios;
static int rx_state;
static short rx_port;
static char rx_buffer[MAXKISSLEN];
static char *rx_bufptr;
static int rx_buflen;
static int tx_kick;
static short tx_port;
static int kam_mode_confirmed;
static unsigned char kam_host_probe[6];
static size_t kam_host_probe_len;
static struct timeval tv;
static struct timezone tz;
static struct timeval tv_old;
static struct timezone tz_old;
static char *buffers;

int tnc_to_kiss = 0 ; 

static union {
  struct sockaddr sa;
  struct sockaddr_in si;
  struct sockaddr_un su;
} addr;

static char helpstr[256];
int udpsock;
int sock;
struct sockaddr_in udpbind;
struct sockaddr_in to;
struct sockaddr_in from;
int fromlen;

/* defines for rx_state */
#define ST_BEGIN 0
#define ST_PORT 1
#define ST_DATA 2
#define ST_ESC 3

/* special codes used for KISS-protocol */
#define FEND 0xC0
#define FESC 0xDB
#define TFEND 0xDC
#define TFESC 0xDD

#define TTKISS "\033@k\r\n"

static int exit_all();
static void tray_quit(void);

/* dummy data */
unsigned short p1end;
unsigned short p2strt;

/* warning/error logging */
void put_error(char *str)
{
  FILE *fp;
  
  if (!use_socket) {
    fprintf(stderr,"%s\r\n",str);
  }
  else {
    if (*tfkiss_errfile != '\0') {
      fp = fopen(tfkiss_errfile,"a+");
      if (fp != NULL) {
        fprintf(fp,"%s\n",str);
        fclose(fp);
      }
    }
  }
}

/* dummy procedures */
void DIinc()
{
}

void decEI()
{
}

BOOLEAN iscd()
{
  return(FALSE);
}

BOOLEAN CONled(BOOLEAN dummy)
{
  return(FALSE);
}

BOOLEAN STAled(BOOLEAN dummy)
{
  return(FALSE);
}

void xonctl()
{
}

void pushtx()
{
}

void reset()
{
  terminated = 1;
/*
  put_error("reset forced");
  exit_all();
  exit(1);
*/
}

/* allocb() found no free buffer. On the TNC, reset() restarted the firmware
 * here; ours returns, and allocb() would then hand out the head of the empty
 * free list as a buffer. So this one must not return. */
void nobufs()
{
  put_error("no free buffers left, exiting");
  exit_all();
  exit(1);
}

void kiss()
{
}

/* real procedures */

char *minmem()
{
  return(buffers);
}

char *maxmem()
{
  return(buffers+BUFFERSIZE-1);
}

/* from buildsaddr.c */
struct sockaddr *build_sockaddr(const char *name, int *addrlen)
{

  char *host_name;
  char *serv_name;
  char buf[1024];

  memset((char *) &addr, 0, sizeof(addr));
  *addrlen = 0;

  host_name = strcpy(buf, name);
  serv_name = strchr(buf, ':');
  if (!serv_name) return 0;
  *serv_name++ = 0;
  if (!*host_name || !*serv_name) return 0;

  if (!strcmp(host_name, "local") || !strcmp(host_name, "unix")) {
    addr.su.sun_family = AF_UNIX;
    *addr.su.sun_path = 0;
    if (*serv_name != '/') strcpy(addr.su.sun_path,tfkiss_run_dir);
    strcat(addr.su.sun_path, serv_name);
    *addrlen = sizeof(struct sockaddr_un);
    return &addr.sa;
  }

  addr.si.sin_family = AF_INET;

  if (!strcmp(host_name, "*")) {
    addr.si.sin_addr.s_addr = INADDR_ANY;
  } else if (!strcmp(host_name, "loopback")) {
    addr.si.sin_addr.s_addr = inet_addr("127.0.0.1");
  } else if ((addr.si.sin_addr.s_addr = inet_addr(host_name)) == -1) {
    struct hostent *hp = gethostbyname(host_name);
    endhostent();
    if (!hp) return 0;
    addr.si.sin_addr.s_addr = ((struct in_addr *) (hp->h_addr))->s_addr;
  }

  if (isdigit(*serv_name & 0xff)) {
    addr.si.sin_port = htons(atoi(serv_name));
  } else {
    struct servent *sp = getservbyname(serv_name, (char *) 0);
    endservent();
    if (!sp) return 0;
    addr.si.sin_port = sp->s_port;
  }

  *addrlen = sizeof(struct sockaddr_in);
  return &addr.sa;
}

void init_console()
{
  tcgetattr(0,&okbd_termios);
  nkbd_termios = okbd_termios;
  nkbd_termios.c_cc[VTIME] = 0;
  nkbd_termios.c_cc[VMIN] = 1;
  nkbd_termios.c_cc[VSTART] = -1;
  nkbd_termios.c_cc[VSTOP] = -1;
  nkbd_termios.c_iflag = 0;
  nkbd_termios.c_iflag |= (IGNBRK|ICRNL);
  nkbd_termios.c_oflag = 0;
  /* Keep terminal-generated job-control signals available in console mode. */
  nkbd_termios.c_lflag = ISIG;
  nkbd_termios.c_cflag |= (CS8|CREAD|CLOCAL);
#ifdef HAVE_CRTSCTS
  nkbd_termios.c_cflag &= ~(CSTOPB|PARENB|PARODD|CRTSCTS|HUPCL); 
#else
  nkbd_termios.c_cflag &= ~(CSTOPB|PARENB|PARODD|HUPCL);
#endif
  tcsetattr(0,TCSADRAIN,&nkbd_termios);
  hostq_root = NULL;
  hostq_last = NULL;
  hostq_len = 0;
}

void exit_console()
{
  struct hostqueue *hostq_ptr;
  
  while (hostq_root != NULL) {
    hostq_ptr = hostq_root;
    hostq_root = hostq_ptr->next;
    free(hostq_ptr);
  }
  hostq_last = NULL;
  hostq_len = 0;
  tcsetattr(0,TCSADRAIN,&okbd_termios);
}

/*
 * Collect the KAM's reply to a command that was just written.
 * Returns 1 as soon as the command prompt ("cmd:") is seen, 0 when
 * the timeout expires first.
 */
static int kam_collect_response(int fd, char *response, size_t capacity,
                                int timeout_ms)
{
  unsigned char input[256];
  size_t response_len = 0;
  struct timeval deadline;

  if (capacity == 0)
    return 0;
  response[0] = '\0';
  gettimeofday(&deadline, NULL);
  deadline.tv_sec += timeout_ms / 1000;
  deadline.tv_usec += (timeout_ms % 1000) * 1000;
  if (deadline.tv_usec >= 1000000) { deadline.tv_sec++; deadline.tv_usec -= 1000000; }
  for (;;) {
    struct timeval now, timeout;
    fd_set readable;
    int ready;
    ssize_t count;
    gettimeofday(&now, NULL);
    timeout.tv_sec = deadline.tv_sec - now.tv_sec;
    timeout.tv_usec = deadline.tv_usec - now.tv_usec;
    if (timeout.tv_usec < 0) { timeout.tv_sec--; timeout.tv_usec += 1000000; }
    if (timeout.tv_sec < 0 || (timeout.tv_sec == 0 && timeout.tv_usec == 0))
      break;
    FD_ZERO(&readable);
    FD_SET(fd, &readable);
    ready = select(fd + 1, &readable, NULL, NULL, &timeout);
    if (ready < 0 && errno == EINTR) continue;
    if (ready <= 0) break;
    count = read(fd, input, sizeof(input));
    if (count <= 0) continue;
    for (ssize_t i = 0; i < count; ++i) {
      if (response_len + 1 < capacity) {
        response[response_len++] = (char)input[i];
        response[response_len] = '\0';
      }
      if (response_len >= 4 &&
          memcmp(response + response_len - 4, "cmd:", 4) == 0)
        return 1;
    }
  }
  return 0;
}

/*
 * Bounded settle phase for the RESET written after a mode switch.
 * The KAM echoes the command and may print short boot text before
 * its KISS interface is live; those bytes must reach this drain and
 * never the normal KISS decoder. Success requires the reset echo to
 * have been seen and a quiet interval to have passed afterwards.
 * Seeing the command prompt ("cmd:") during the drain means the
 * unit is still in terminal mode, which is an error. The whole wait
 * is bounded by an upper timeout.
 * Returns 0 when settled, 1 when a command prompt was detected,
 * 2 when the timeout expired or the fd misbehaved.
 */
static int kam_settle_after_reset(int fd, int quiet_ms, int timeout_ms)
{
  unsigned char input[256];
  struct timeval deadline;
  struct timeval last_byte;
  unsigned char tail[4];
  size_t tail_len = 0;
  int saw_echo = 0;
  int prompt_seen = 0;
  const long select_ms = 20;

  gettimeofday(&deadline, NULL);
  deadline.tv_sec += timeout_ms / 1000;
  deadline.tv_usec += (timeout_ms % 1000) * 1000;
  if (deadline.tv_usec >= 1000000) { deadline.tv_sec++; deadline.tv_usec -= 1000000; }
  last_byte.tv_sec = 0;
  last_byte.tv_usec = 0;
  for (;;) {
    struct timeval now, timeout;
    fd_set readable;
    int ready;
    ssize_t count;
    long remain_ms;
    long slice_ms;

    gettimeofday(&now, NULL);
    remain_ms = (deadline.tv_sec - now.tv_sec) * 1000L +
                (deadline.tv_usec - now.tv_usec) / 1000L;
    if (remain_ms <= 0)
      return prompt_seen ? 1 : 2;
    if (saw_echo) {
      long quiet_seen = (now.tv_sec - last_byte.tv_sec) * 1000L +
                        (long)(now.tv_usec - last_byte.tv_usec) / 1000L;
      if (quiet_seen >= quiet_ms)
        return prompt_seen ? 1 : 0;
    }
    slice_ms = (remain_ms < select_ms) ? remain_ms : select_ms;
    timeout.tv_sec = slice_ms / 1000;
    timeout.tv_usec = (slice_ms % 1000) * 1000;
    FD_ZERO(&readable);
    FD_SET(fd, &readable);
    ready = select(fd + 1, &readable, NULL, NULL, &timeout);
    if (ready < 0) {
      if (errno == EINTR) continue;
      return prompt_seen ? 1 : 2;
    }
    if (ready <= 0) continue;
    count = read(fd, input, sizeof(input));
    if (count <= 0) continue;
    saw_echo = 1;
    gettimeofday(&last_byte, NULL);
    for (int i = 0; i < (int)count; i++) {
      if (tail_len < sizeof(tail))
        tail[tail_len++] = input[i];
      else {
        memmove(tail, tail + 1, sizeof(tail) - 1);
        tail[sizeof(tail) - 1] = input[i];
      }
      if (tail_len == sizeof(tail) && memcmp(tail, "cmd:", sizeof(tail)) == 0)
        prompt_seen = 1;
    }
  }
}

/* quiet: don't print why it failed; the daemon has closed stdout, and a
 * lost link is tried again and again */
static int init_kisslink(char *serstr,int speed, int speedflag, int quiet)
{
#ifdef USE_BLUETOOTH
  struct sockaddr_rc addr = { 0 };
  int btsock;
#endif
  int is_bluetooth = 0;

  (void)speedflag;
    
#ifdef USE_BLUETOOTH
  if (use_bluetooth && strlen(bluetooth_mac) > 0) {
    is_bluetooth = 1;
    if (!quiet) printf("Use Bluetooth RFCOMM device %s\n", bluetooth_mac);
    if ((btsock = socket(AF_BLUETOOTH, SOCK_STREAM, BTPROTO_RFCOMM)) == -1) {
      if (!quiet) printf("Error: can't create Bluetooth RFCOMM socket\n");
      return(1);
    }
     
    addr.rc_family = AF_BLUETOOTH;
    {
      unsigned int h1,h2,h3,h4,h5,h6;
      if (sscanf(bluetooth_mac,"%2x:%2x:%2x:%2x:%2x:%2x", &h1,&h2,&h3,&h4,&h5,&h6) != 6) {
        if (!quiet) printf("Error: invalid Bluetooth MAC address format\n");
        close(btsock);
        return(1);
      }
      addr.rc_bdaddr.b[5] = h1;
      addr.rc_bdaddr.b[4] = h2;
      addr.rc_bdaddr.b[3] = h3;
      addr.rc_bdaddr.b[2] = h4;
      addr.rc_bdaddr.b[1] = h5;
      addr.rc_bdaddr.b[0] = h6;
    }
    addr.rc_channel = (uint8_t)1;
     
    if (connect(btsock, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
      if (!quiet) printf("Error: can't connect to Bluetooth device %s\n", bluetooth_mac);
      close(btsock);
      return(1);
    }
     
    kisslink = btsock;
  } else {
    if ((kisslink = open(serstr,O_RDWR|O_NONBLOCK|O_NOCTTY)) == -1) {
      if (!quiet) printf("Error: can't open kisslink port %s \n", serstr );
      return(1);
    }
  }
#else
  if ((kisslink = open(serstr,O_RDWR|O_NONBLOCK|O_NOCTTY)) == -1) {
    if (!quiet) printf("Error: can't open kisslink port %s \n", serstr );
    return(1);
  }
#endif
  if (debug)
    printf ( "successfully opened kisslink port \n");
  if (!is_bluetooth) {
  tcgetattr(kisslink,&org_termios);

  wrk_termios = org_termios;
  wrk_termios.c_cc[VTIME] = 0;
  wrk_termios.c_cc[VMIN] = 0;
  wrk_termios.c_iflag = 0;
#ifdef LOOK_OVERRUN
  wrk_termios.c_iflag |= (INPCK|IGNBRK);
#else
  wrk_termios.c_iflag |= IGNBRK;
#endif
  wrk_termios.c_oflag = 0;
  wrk_termios.c_lflag = 0;
  wrk_termios.c_cflag |= (CS8|CREAD|CLOCAL);
#ifdef HAVE_CRTSCTS
  wrk_termios.c_cflag &= ~(CSTOPB|PARENB|PARODD|CRTSCTS|HUPCL);
#else
  wrk_termios.c_cflag &= ~(CSTOPB|PARENB|PARODD|HUPCL);
#endif
  cfsetispeed(&wrk_termios,speed);
  cfsetospeed(&wrk_termios,speed);

  tcsetattr(kisslink,TCSADRAIN,&wrk_termios);
  }
  rx_state = ST_BEGIN;
  rx_port = 0;
  tx_kick = 0;
  tx_port = 0;
  kam_mode_confirmed = 0;
  kam_host_probe_len = 0;

  dotokiss() ; 

  if (kam_active) {
    static const unsigned char prompt_probe = '\r';
    static const unsigned char hostmode_exit[] = {FEND, 'Q', FEND};

    static const unsigned char intface_kiss[] = "INTFACE KISS\r";
    static const unsigned char kissmode_on[] = "KISSMODE ON\r";
    static const unsigned char reset_cmd[] = "RESET\r";
    unsigned char input[256];
    char response[512];
    size_t response_len = 0;
    int saw_prompt = 0;
    int saw_hostmode = 0;
    int saw_autobaud = 0;
    int saw_callsign_prompt = 0;
    struct timeval deadline;

    if (write(kisslink, &prompt_probe, 1) != 1) {
      put_error("Kantronics KAM: failed to probe command prompt");
      return 1;
    }
    gettimeofday(&deadline, NULL);
    deadline.tv_sec += 3;
    while (!saw_prompt && !saw_hostmode) {
      struct timeval now, timeout;
      gettimeofday(&now, NULL);
      timeout.tv_sec = deadline.tv_sec - now.tv_sec;
      timeout.tv_usec = deadline.tv_usec - now.tv_usec;
      if (timeout.tv_usec < 0) { timeout.tv_sec--; timeout.tv_usec += 1000000; }
      if (timeout.tv_sec < 0 || (timeout.tv_sec == 0 && timeout.tv_usec == 0)) break;
      fd_set readable;
      FD_ZERO(&readable);
      FD_SET(kisslink, &readable);
      int ready = select(kisslink + 1, &readable, NULL, NULL, &timeout);
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0) break;
      ssize_t count = read(kisslink, input, sizeof(input));
      if (count <= 0) continue;
      for (ssize_t i = 0; i < count; ++i) {
        if (response_len + 1 < sizeof(response)) {
          response[response_len++] = (char)input[i];
          response[response_len] = '\0';
        }
        if (response_len >= 4 &&
            memcmp(response + response_len - 4, "cmd:", 4) == 0)
          saw_prompt = 1;
        if ((response_len >= 3 &&
             memcmp(response + response_len - 3, "S00", 3) == 0) ||
            (response_len >= 6 &&
             memcmp(response + response_len - 6, "LLS00L", 6) == 0))
          saw_hostmode = 1;
        static const char autobaud_prompt[] = "PRESS * TO SET BAUD RATE";
        if (response_len >= sizeof(autobaud_prompt) - 1 &&
            memcmp(response + response_len - (sizeof(autobaud_prompt) - 1),
                   autobaud_prompt, sizeof(autobaud_prompt) - 1) == 0)
          saw_autobaud = 1;
        static const char callsign_prompt[] = "ENTER YOUR CALLSIGN =>";
        if (response_len >= sizeof(callsign_prompt) - 1 &&
            memcmp(response + response_len - (sizeof(callsign_prompt) - 1),
                   callsign_prompt, sizeof(callsign_prompt) - 1) == 0)
          saw_callsign_prompt = 1;
      }
      if (saw_prompt || saw_hostmode || saw_autobaud || saw_callsign_prompt) break;
    }
    if (saw_autobaud || saw_callsign_prompt) {
      if (saw_autobaud) {
        static const unsigned char autobaud_ack = '*';
        if (write(kisslink, &autobaud_ack, 1) != 1) {
          put_error("Kantronics KAM: failed to acknowledge autobaud prompt");
          return 1;
        }
      }
      if (!saw_callsign_prompt && !saw_prompt) {
        response_len = 0;
        response[0] = '\0';
        gettimeofday(&deadline, NULL);
        deadline.tv_sec += 5;
        while (!saw_callsign_prompt && !saw_prompt) {
          struct timeval now, timeout;
          gettimeofday(&now, NULL);
          timeout.tv_sec = deadline.tv_sec - now.tv_sec;
          timeout.tv_usec = deadline.tv_usec - now.tv_usec;
          if (timeout.tv_usec < 0) { timeout.tv_sec--; timeout.tv_usec += 1000000; }
          if (timeout.tv_sec < 0 || (timeout.tv_sec == 0 && timeout.tv_usec == 0)) break;
          fd_set readable;
          FD_ZERO(&readable);
          FD_SET(kisslink, &readable);
          int ready = select(kisslink + 1, &readable, NULL, NULL, &timeout);
          if (ready < 0 && errno == EINTR) continue;
          if (ready <= 0) break;
          ssize_t count = read(kisslink, input, sizeof(input));
          if (count <= 0) continue;
          for (ssize_t i = 0; i < count; ++i) {
            if (response_len + 1 < sizeof(response)) {
              response[response_len++] = (char)input[i];
              response[response_len] = '\0';
            }
            if (response_len >= 22 &&
                memcmp(response + response_len - 22,
                       "ENTER YOUR CALLSIGN =>", 22) == 0)
              saw_callsign_prompt = 1;
            if (response_len >= 4 &&
                memcmp(response + response_len - 4, "cmd:", 4) == 0)
              saw_prompt = 1;
          }
        }
      }
    }
    if (saw_callsign_prompt) {
      /*
       * The KAM asks for a station callsign at boot. tfkiss answers with the
       * fixed placeholder N0CALL so startup never aborts; the operator sets
       * the real station ID later from the KISS console (ESC I).
       */
      static const unsigned char callsign_reply[] = "N0CALL\r";
      if (write(kisslink, callsign_reply, sizeof(callsign_reply)) !=
          (ssize_t)sizeof(callsign_reply)) {
        put_error("Kantronics KAM: failed to send callsign reply");
        return 1;
      }
      saw_prompt = 0;
      response_len = 0;
      response[0] = '\0';
      gettimeofday(&deadline, NULL);
      deadline.tv_sec += 5;
      while (!saw_prompt) {
        struct timeval now, timeout;
        gettimeofday(&now, NULL);
        timeout.tv_sec = deadline.tv_sec - now.tv_sec;
        timeout.tv_usec = deadline.tv_usec - now.tv_usec;
        if (timeout.tv_usec < 0) { timeout.tv_sec--; timeout.tv_usec += 1000000; }
        if (timeout.tv_sec < 0 || (timeout.tv_sec == 0 && timeout.tv_usec == 0)) break;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(kisslink, &readable);
        int ready = select(kisslink + 1, &readable, NULL, NULL, &timeout);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        ssize_t count = read(kisslink, input, sizeof(input));
        if (count <= 0) continue;
        for (ssize_t i = 0; i < count; ++i) {
          if (response_len + 1 < sizeof(response)) {
            response[response_len++] = (char)input[i];
            response[response_len] = '\0';
          }
          if (response_len >= 4 &&
              memcmp(response + response_len - 4, "cmd:", 4) == 0)
            saw_prompt = 1;
        }
      }
    }
    if (saw_hostmode) {
      if (write(kisslink, hostmode_exit, sizeof(hostmode_exit)) !=
          (ssize_t)sizeof(hostmode_exit)) {
        put_error("Kantronics KAM: failed to leave host mode");
        return 1;
      }
      response_len = 0;
      response[0] = '\0';
      saw_prompt = 0;
      gettimeofday(&deadline, NULL);
      deadline.tv_sec += 3;
      while (!saw_prompt) {
        struct timeval now, timeout;
        gettimeofday(&now, NULL);
        timeout.tv_sec = deadline.tv_sec - now.tv_sec;
        timeout.tv_usec = deadline.tv_usec - now.tv_usec;
        if (timeout.tv_usec < 0) { timeout.tv_sec--; timeout.tv_usec += 1000000; }
        if (timeout.tv_sec < 0 || (timeout.tv_sec == 0 && timeout.tv_usec == 0)) break;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(kisslink, &readable);
        int ready = select(kisslink + 1, &readable, NULL, NULL, &timeout);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        ssize_t count = read(kisslink, input, sizeof(input));
        if (count <= 0) continue;
        for (ssize_t i = 0; i < count; ++i) {
          if (response_len + 1 < sizeof(response)) {
            response[response_len++] = (char)input[i];
            response[response_len] = '\0';
          }
          if (response_len >= 4 &&
              memcmp(response + response_len - 4, "cmd:", 4) == 0) {
            saw_prompt = 1;
            break;
          }
        }
      }
    }
    if (!saw_prompt && !saw_hostmode && !saw_autobaud && !saw_callsign_prompt) {
      /* KISS does not answer a CR prompt probe. Use its documented exit frame
       * and require a terminal prompt before attempting command-mode setup. */
      static const unsigned char kiss_exit_probe[] = {FEND, 0xff, FEND};
      static const unsigned char expected_banner[] =
          {FEND, FEND, 'S', '0', '0', FEND};
      response_len = 0;
      response[0] = '\0';
      if (write(kisslink, kiss_exit_probe, sizeof(kiss_exit_probe)) !=
          (ssize_t)sizeof(kiss_exit_probe)) {
        put_error("Kantronics KAM: failed to send automatic KISS-mode probe");
        return 1;
      }
      gettimeofday(&deadline, NULL);
      deadline.tv_sec += 3;
      while (!saw_prompt && !saw_hostmode) {
        struct timeval now, timeout;
        gettimeofday(&now, NULL);
        timeout.tv_sec = deadline.tv_sec - now.tv_sec;
        timeout.tv_usec = deadline.tv_usec - now.tv_usec;
        if (timeout.tv_usec < 0) { timeout.tv_sec--; timeout.tv_usec += 1000000; }
        if (timeout.tv_sec < 0 || (timeout.tv_sec == 0 && timeout.tv_usec == 0)) break;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(kisslink, &readable);
        int ready = select(kisslink + 1, &readable, NULL, NULL, &timeout);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        ssize_t count = read(kisslink, input, sizeof(input));
        if (count <= 0) continue;
        for (ssize_t i = 0; i < count; ++i) {
          if (response_len + 1 < sizeof(response)) {
            response[response_len++] = (char)input[i];
            response[response_len] = '\0';
          }
          if (response_len >= 4 &&
              memcmp(response + response_len - 4, "cmd:", 4) == 0)
            saw_prompt = 1;
          if ((response_len >= 3 &&
               memcmp(response + response_len - 3, "S00", 3) == 0) ||
              (response_len >= 6 &&
               memcmp(response + response_len - 6, "LLS00L", 6) == 0) ||
              (response_len >= sizeof(expected_banner) &&
               memcmp(response + response_len - sizeof(expected_banner),
                      expected_banner, sizeof(expected_banner)) == 0))
            saw_hostmode = 1;
        }
      }
      if (saw_hostmode) {
        if (write(kisslink, hostmode_exit, sizeof(hostmode_exit)) !=
            (ssize_t)sizeof(hostmode_exit)) {
          put_error("Kantronics KAM: failed to leave detected host mode");
          return 1;
        }
        response_len = 0;
        response[0] = '\0';
        saw_prompt = kam_collect_response(kisslink, response, sizeof(response), 3000);
        if (!saw_prompt)
          put_error("Kantronics KAM: host-mode exit probe did not return command prompt");
      }
      if (saw_prompt && debug)
        printf("Kantronics KAM: KISS exit probe returned command prompt; starting KISS setup\n");
    }
    if (saw_prompt) {
      /*
       * Firmware 6.0 (live evidence: KAM-61352321-6.0) switches the
       * serial interface with "INTFACE KISS" and answers "EH?" to
       * "KISSMODE ON"; the legacy 2.x firmware only knows
       * "KISSMODE ON". Try the 6.0 command first, fall back to the
       * legacy command when the unit rejects it or stays silent,
       * then commit the switch with RESET.
       */
      int intface_ok = 0;

      if (write(kisslink, intface_kiss, sizeof(intface_kiss) - 1) !=
          (ssize_t)(sizeof(intface_kiss) - 1)) {
        put_error("Kantronics KAM: failed to send INTFACE KISS");
        return 1;
      }
      if (kam_collect_response(kisslink, response, sizeof(response), 300))
        intface_ok = (strstr(response, "EH?") == NULL);
      if (!intface_ok &&
          write(kisslink, kissmode_on, sizeof(kissmode_on) - 1) !=
              (ssize_t)(sizeof(kissmode_on) - 1)) {
        put_error("Kantronics KAM: failed to send KISSMODE ON fallback");
        return 1;
      }
      if (write(kisslink, reset_cmd, sizeof(reset_cmd) - 1) !=
          (ssize_t)(sizeof(reset_cmd) - 1)) {
        put_error("Kantronics KAM: failed to send RESET after mode switch");
        return 1;
      }
      /*
       * Bounded settle: drain the reset echo/boot text before
       * confirming KISS mode. While the switch is unconfirmed, no
       * parameter frames may go out, otherwise we race the reset
       * and the echoes of those frames are misdecoded.
       */
      switch (kam_settle_after_reset(kisslink, 300, 2000)) {
      case 0:
        kam_mode_confirmed = 1;
        if (debug)
          printf("Kantronics KAM: RESET settled, KISS mode confirmed\n");
        break;
      case 1:
        put_error("Kantronics KAM: command prompt seen after RESET; KISS transition unconfirmed, holding parameter frames");
        break;
      default:
        put_error("Kantronics KAM: no reset echo with quiet interval before timeout; KISS transition unconfirmed, holding parameter frames");
        break;
      }
    }
    if (!saw_prompt && !saw_hostmode)
      put_error("Kantronics KAM: mode unknown after command and KISS-exit probes; holding parameter and data frames");
  }

  return(0);
}
 
static int exit_kisslink()
{
  if (kisslink == -1) return(0);
  if (kam_active) {
    static const unsigned char kiss_exit[] = {FEND, 0xff, FEND};
    if (write(kisslink, kiss_exit, sizeof(kiss_exit)) !=
        (ssize_t)sizeof(kiss_exit))
      put_error("Kantronics KAM: could not confirm KISS exit frame was written");
  }
  if (pakratt232_enable) {
    pakratt232_close(kisslink);
    return 0;
  }
  if (use_bluetooth && strlen(bluetooth_mac) > 0) {
    close(kisslink);
  } else {
    tcsetattr(kisslink,TCSADRAIN,&org_termios);
    close(kisslink);
  }
  return(0);
}

static int init_axip()
{

/*
 * The bzero is not strictly required - it simply zeros out the
 * address structure.  Since both to and from are static, they are
 * already clear.
 */
  bzero( (char *)&to, sizeof(struct sockaddr) );
  to.sin_family = AF_INET;

  bzero( (char *)&from, sizeof(struct sockaddr) );
  from.sin_family = AF_INET;

  bzero( (char *)&udpbind, sizeof(struct sockaddr) );
  udpbind.sin_family = AF_INET;

  if (ip_mode) {
    sock = socket(AF_INET,SOCK_RAW,IPPROTO_AX25);
    if (sock < 0) {
      printf("Error: can't open raw socket");
      return(1);
    }
    if (fcntl(sock,F_SETFL,FNDELAY) < 0) {
      printf("Error: can't set non-blocking I/O on raw socket");
      close(sock);
      exit(1);
    }
  }

  if (udp_mode) {
    udpsock = socket(AF_INET,SOCK_DGRAM,0);
    if (udpsock < 0) {
      printf("Error: can't open udp socket");
      return(1);
    }
    if (fcntl(udpsock,F_SETFL,FNDELAY) < 0) {
      printf("Error: can't set non-blocking I/O on UDP socket");
      close(udpsock);
      return(1);
    }
/*
 * Ok, the udp socket is open.  Now express our interest in receiving
 * data destined for a particular socket.
 */
    udpbind.sin_addr.s_addr = INADDR_ANY;
    udpbind.sin_port = my_udp;
    if (bind(udpsock,(struct sockaddr *)&udpbind,sizeof udpbind) < 0){
      printf("Error: can't bind udp socket");
      close(udpsock);
      return(1);
    }
  }
  return(0);
}

static void exit_axip()
{
  if (ip_mode) close(sock);
  if (udp_mode) close(udpsock);
}

static void alloc_hostqbuf()
{
  struct hostqueue *hostq_ptr;
  
  hostq_ptr = (struct hostqueue *) malloc(sizeof(struct hostqueue));
  if (hostq_ptr == NULL) {
    put_error("malloc failed for hostqueue!");
    exit_all();
    exit(1);
  }
  hostq_ptr->first = 0;
  hostq_ptr->last = 0;
  hostq_ptr->next = NULL;
  if (hostq_root == NULL) {
    hostq_root = hostq_ptr;
  }
  else {
    hostq_last->next = hostq_ptr;
    hostq_last = hostq_ptr;
  }
  hostq_last = hostq_ptr;
}

/* put one character in host-queue */
static void puthostq(char ch)
{
  struct hostqueue *hostq_ptr;
  
  if (hostq_root == NULL) {
    alloc_hostqbuf();
  }
  hostq_ptr = hostq_last;
  if (hostq_ptr->last >= HOSTQ_BUFLEN) {
    alloc_hostqbuf();
    hostq_ptr = hostq_last;
  }
  hostq_ptr->buffer[hostq_ptr->last] = ch;
  hostq_ptr->last++;
  hostq_len++;
}

/* get one character out of host-queue */
static char gethostq()
{
  struct hostqueue *hostq_ptr;
  char ch;
  
  if ((hostq_len == 0) || (hostq_root == NULL)) return(0); /* sanity check */
  hostq_ptr = hostq_root;
  ch = hostq_ptr->buffer[hostq_ptr->first];
  hostq_ptr->first++;
  hostq_len--;
  if ((hostq_ptr->first == hostq_ptr->last) ||
      (hostq_ptr->first == HOSTQ_BUFLEN)) {
    if (hostq_ptr->next == NULL) {
      hostq_root = NULL;
      hostq_last = NULL;
    }
    else {
      hostq_root = hostq_ptr->next;
    }
    free(hostq_ptr);
  }
  return(ch);
}

/* txqueue always empty */
BOOLEAN ishput()
{
  return(FALSE);
}

/* send one character to console */
void hputc(char ch)
{
  int res;


  if (use_terminal) {
    (void)((write(1,&ch,1) == -1) ? 0 : 1);
  }
  if (use_socket) {
    if (connected) {
      res = write(consockfd,&ch,1);
      if (res == -1) {
        close(consockfd);
        connected = 0;
      }
    }
  }
  else if (!use_terminal) {
    (void)((write(1,&ch,1) == -1) ? 0 : 1);
  }
}

/* return if character available */
BOOLEAN ishget()
{
  if (hostq_len) return(TRUE);
  else return(FALSE);
}

/* get one character from console */
unsigned short hgetc()
{
  char ch;
  
  ch = gethostq();
  return(ch);
}

/* put received characters in hostbuffer */
static void host_to_queue(char *buffer,int len)
{
  char *bufptr;
  int i;
  
  if (debug) {
    printf("Debug host_to_queue: ");
    for (size_t i = 0; i < len; i++) {
      printf("%d ", buffer[i]);
    }
    printf("\n");
  }

  bufptr = buffer;
  i = 0;
  while (i < len) {
    puthostq(*bufptr);
    i++;
    bufptr++;
  }
}

/* send a command over kisslink */
void send_kisscmd(int cmd,int value)
{
  char tx_buffer[10];
  char *tx_bufptr;
  int len;
  char val2;

  if (!kiss_active || (kisslink == -1)) return;
  if (kam_active && !kam_mode_confirmed) return;
  if (pakratt232_enable) return;
  if (kisstype == KISS_RMNC) return;
  if ((cmd < CMD_TXDELAY) || (cmd > CMD_FULLDUP)) return;
  tx_bufptr = tx_buffer;
  *tx_bufptr++ = FEND;
  *tx_bufptr++ = (char)(cmd | (kam_active ? (kam_channel << 4) : 0));
  len = 2;
  val2 = (char)(value & 0xFF);
  switch (val2) {
  case FEND:
    *tx_bufptr++ = FESC;
    *tx_bufptr++ = TFEND;
    len += 2;
    break;
  case FESC:
    *tx_bufptr++ = FESC;
    *tx_bufptr++ = TFESC;
    len += 2;
    break;
  default:
    *tx_bufptr++ = val2;
    len++;
    break;
  }
  *tx_bufptr++ = FEND;
  len++;
  (void)((write(kisslink,tx_buffer,len) == -1) ? 0 : 1);;
}

/* send all frames in txbuffer over kisslink */
static void kissframe_to_tnc()
{
  char tx_buffer[1024];
  char *tx_bufptr;
  int len;
  unsigned short ch1;
  int frame_end;
  int i;
  char tmp_buffer[MAXKISSLEN];
  char *tmp_bufptr;
  int tmp_buflen;
  
  while (tx_kick) {
    tx_kick = 0;
    frame_end = 0;
    tmp_bufptr = tmp_buffer;
    *tmp_bufptr++ = 0x00;
    tmp_buflen = 1;
    while (!frame_end) {
      ch1 = l1get((short)(0x0000 + tx_port * 0x100));
      if (ch1 & 0x8000) {
        frame_end = 1;
        if ((ch1 & 0xFF) != 0x01) {
          tx_kick = 1;
        }
      }
      else {
        *tmp_bufptr++ = (char)(ch1 & 0xFF);
        tmp_buflen++;
      }
    }
    if (axip_active) {
      if (from_kiss(tmp_buffer + 1,tmp_buflen - 1)) continue;
    }
    if (!kiss_active || (kisslink == -1)) continue; /* L2 repeats it */
    if (pakratt232_enable) {
      (void)pakratt232_send_raw(kisslink,
                                (unsigned char *)tmp_buffer + 1,
                                (size_t)(tmp_buflen - 1));
      continue;
    }
    switch (kisstype) {
    case KISS_NORMAL:
      *tmp_buffer = (char)(kam_active ? (kam_channel << 4) : 0x00);
      break;
    case KISS_SMACK:
      *tmp_buffer = 0x80;
      append_crc_16(tmp_buffer,&tmp_buflen);
      break;
    case KISS_RMNC:
      *tmp_buffer = 0x20;
      append_crc_rmnc(tmp_buffer,&tmp_buflen);
      break;
    }
    tx_bufptr = tx_buffer;
    *tx_bufptr++ = FEND;
    len = 1;
    tmp_bufptr = tmp_buffer;
    for (i=0;i<tmp_buflen;i++) {
      switch (*tmp_bufptr) {
      case FEND:
        *tx_bufptr++ = FESC;
        *tx_bufptr++ = TFEND;
        len += 2;
        break;
      case FESC:
        *tx_bufptr++ = FESC;
        *tx_bufptr++ = TFESC;
        len += 2;
        break;
      default:
        *tx_bufptr++ = *tmp_bufptr;
        len++;
        break;
      }
      tmp_bufptr++;
    }
    *tx_bufptr++ = FEND;
    len++;
    (void)((write(kisslink,tx_buffer,len) == -1) ? 0 : 1);;
  }
}

/* put received frame into The Firmware buffers */
static void frame_to_l1(char *buffer,int len)
{
  int i;

  if (debug)
    printf("frame_to_l1: rx_port=%d len=%d, buffer=\"%.*s\"\n", rx_port, len, len, buffer);

  l1put((short)(0x8001 + rx_port * 0x100));
  for (i=0;i<len;i++) {
    l1put((short)(0x0000+(buffer[i]&0xFF)+rx_port*0x100));
  }
  l1put((short)(0x8000 + rx_port * 0x100));
}

static void frame_valid(char *buffer,int len,int type)
{
  switch (type) {
  case KISS_NORMAL:
    if (len > MAXFRAMELEN)
      put_error("frame too long");
    else
      frame_to_l1(buffer+1,len-1);
    break;
  case KISS_SMACK:
    if (check_crc_16(buffer,&len))
      put_error("SMACK: CRC-error");
    else
      frame_to_l1(buffer+1,len-1);
    break;
  case KISS_RMNC:
    if (check_crc_rmnc(buffer,&len))
      put_error("RMNC: CRC-error");
    else
      frame_to_l1(buffer+1,len-1);
    break;
  }
}


/* Convert ascii callsign to internal format */
int
a_to_call(text, tcall)
char *text;
unsigned char *tcall;
{
  int i;
  int ssid;
  unsigned char c;

  if (strlen(text) == 0) return -1;

  ssid = 0;
  for (i = 0;i < 6;i++) {
    tcall[i]=(' '<<1);
  }
  tcall[6] = '\0';

  for (i = 0;i < strlen(text);i++) {
    c = text[i];
    if (c == '-') {
      ssid = atoi(&text[i+1]);
      if (ssid > 15) return -1;
      tcall[6] = (ssid << 1);
      return 0;
    }
    if (islower(c)) c = toupper(c);
    if (i > 5) return -1;
    tcall[i] = (c << 1);
  }
  return 0;
}

/* Convert internal callsign to printable format */
char *
call_to_a(tcall)
unsigned char *tcall;
{
  int i;
  int ssid;
  char *tptr;
  static char t[10];

  for(i = 0,tptr = t;i < 6;i++) {
    if (tcall[i]==(' ' << 1)) break;
    *tptr = tcall[i]>>1;
    tptr++;
  }

  ssid = (tcall[6] >> 1) & 0x0f;
  if (ssid > 0) {
    *tptr = '-';
    tptr++;
    if (ssid > 9) {
      *tptr = '1';
      tptr++;
      ssid -= 10;
    }
    *tptr = '0' + ssid;
    tptr++;
  }

  *tptr = '\0';
  return &t[0];
}

/* interface-procedure for axip */
void send_kiss(type,buf,len)
unsigned char type;
unsigned char *buf;
int len;
{
  rx_port = (type & 0x70) >> 4;
  if (len > MAXKISSLEN) {
    put_error("AXIP: received frame too long");
    return;
  }
  *rx_buffer = rx_port;
  memcpy(rx_buffer+1,buf,len);
  frame_valid(rx_buffer,len+1,KISS_NORMAL);
}

/* process an I/O error; return true if a retry is needed */
static int
io_error(oops,mode)
int oops;			/* the error flag; < 0 indicates a problem */
int mode;			/* the fd on which we got the error */
{

  if (oops >= 0) return 0;	/* do we have an error ? */

  if (errno == EINTR) return 1;	/* always retry on writes */
  if (mode == IP_MODE) {
    if (errno == EMSGSIZE) {	/* msg too big, drop it */
      put_error("AXIP: message too big");
      return 0;
    }
    if (errno == ENOBUFS) {	/* congestion; sleep + retry */
      put_error("AXIP: send congestion on raw ip, sleeping and retrying!");
      (void)usleep(100000);
      return 1;
    }
    if (errno == EWOULDBLOCK) {
      put_error("AXIP: send on raw ip would block, sleeping and retrying!");
      (void)usleep(100000);	/* sleep a bit */
      return 1;		/* and retry */
    }
    put_error("AXIP: can't write to raw ip socket");
    return 0;
  } else if(mode == UDP_MODE){
   if (errno == EMSGSIZE) {	/* msg too big, drop it */
     put_error("AXIP: message dropped on udp socket");
     return 0;
   }
   if (errno == ENOBUFS) {	/* congestion; sleep + retry */
     put_error("AXIP: send congestion on udp, sleeping and retrying!");
     (void)usleep(100000);
     return 1;
   }
   if (errno == EWOULDBLOCK) {
     put_error("AXIP: send on udp would block, sleeping and retrying!");
     (void)usleep(100000);	/* sleep a bit */
     return 1;		/* and retry */
   }
   put_error("AXIP: can't write to udp socket");
   return(0);
 }
 return(0); /* unspecified error */
}

/* Send an IP frame */
void
send_ip(buf, l, targetip)
unsigned char *buf;
int l;
unsigned char *targetip;
{
  int n;

  if (l <= 0) return;
  (void)memcpy((char *)&to.sin_addr,targetip,4);
  (void)memcpy((char *)&to.sin_port,&targetip[4],2);
  sprintf(helpstr,"sendipdata to=%s %s %d l=%d",
        (char *)inet_ntoa(to.sin_addr),
        to.sin_port ? "udp" : "ip",
        ntohs(to.sin_port), l);
  LOGL4(helpstr);
  if (to.sin_port) {
    if (udp_mode) {
      do {
        n = sendto(udpsock, buf, l, 0,
                   (struct sockaddr *)&to, sizeof to);
      } while(io_error(n,UDP_MODE));
    }
  } else {
    if (ip_mode) {
      do {
        n = sendto(sock, buf, l, 0,
                   (struct sockaddr *)&to, sizeof to);
      } while(io_error(n,IP_MODE));
    }
  }
}


/* put data received over kisslink in rxbuffer */
static void framedata_to_queue(char *buffer,int len)
{
  char *bufptr;
  int i;
  char ch;
  char tmpstr[MAXCHAR];

  if (debug) {
    if (len >= MAXCHAR) len = MAXCHAR - 1;
    for (i = 0; i < len; i++) {
        char c = buffer[i];
        if (c >= 32 && c <= 126)
            tmpstr[i] = c;
        else
            tmpstr[i] = '.';
    }
    tmpstr[len] = '\0';
    printf("framedata_to_queue: len=%d, buffer=\"%s\"\n", len, tmpstr);
  }

  i = 0;
  bufptr = buffer;
  while (i < len) {
    ch = *bufptr;
    switch (rx_state) {
    case ST_BEGIN:
      if (ch == FEND) {
        rx_state = ST_PORT;
      }
      break;
    case ST_PORT:
      /* ignore additional FEND */
      if (ch != FEND) {
        switch (kisstype) {
        case KISS_NORMAL:
          if ((ch & 0x8F) == 0x00) {
            rx_port = (ch & 0x70) >> 4;
          }
          else
            rx_state = ST_BEGIN;
          break;
        case KISS_SMACK:
          if ((ch & 0x8F) == 0x80) {
            rx_port = (ch & 0x70) >> 4;
          }
          else
            rx_state = ST_BEGIN;
          break;
        case KISS_RMNC:
          if ((ch & 0xFF) == 0x20) {
            rx_port = 0;
          }
          else
            rx_state = ST_BEGIN;
          break;
        }
        if (rx_state != ST_BEGIN) {
          /* Standard KISS supports only port 0 here; KAM routes both radios. */
          if (rx_port != 0x00 && !kam_active) {
            rx_state = ST_BEGIN;
            sprintf(tmpstr,"illegal port received: %d",rx_port);
            put_error(tmpstr);
          }
          else {
            rx_state = ST_DATA;
            rx_bufptr = rx_buffer;
            *rx_bufptr++ = ch;
            rx_buflen = 1;
          }
        }
      }
      break;
    case ST_DATA:
      switch (ch) {
      case FEND:
        frame_valid(rx_buffer,rx_buflen,kisstype);
        if (debug) {
          int j;
          printf("framedata_to_queue: COMPLETE frame received, len=%d\n", rx_buflen);
          printf("  Data (ASCII): \"");
          for (j = 0; j < rx_buflen; j++) {
            char c = rx_buffer[j];
            if (c >= 32 && c <= 126)
              putchar(c);
            else
              putchar('.');
          }
        }
        rx_state = ST_PORT;
        break;
      case FESC:
        rx_state = ST_ESC;
        break;
      default:
        *rx_bufptr = ch;
        rx_bufptr++;
        rx_buflen++;
        if (rx_buflen > MAXKISSLEN) {
          rx_state = ST_BEGIN;
          put_error("frame too long");
        }
        break;
      }
      break;
    case ST_ESC:
      switch (ch) {
      case TFEND:
        *rx_bufptr = FEND;
        rx_bufptr++;
        rx_buflen++;
        if (rx_buflen > MAXKISSLEN) {
          rx_state = ST_BEGIN;
          put_error("frame too long");
        }
        else
          rx_state = ST_DATA;
        break;
      case TFESC:
        *rx_bufptr = FESC;
        rx_bufptr++;
        rx_buflen++;
        if (rx_buflen > MAXKISSLEN) {
          rx_state = ST_BEGIN;
          put_error("frame too long");
        }
        else
          rx_state = ST_DATA;
        break;
      default:
        rx_state = ST_BEGIN;
        sprintf(tmpstr,"illegal character after FESC: %x",ch);
        put_error(tmpstr);
        break;
      }
      break;  
    }
    bufptr++;
    i++;
  }
}

/* there is something in txbuffer */
void kicktx(char port)
{
  char tmpstr[MAXCHAR];
  
  if (port == 0) {
    tx_kick = 1;
  }
  else {
    sprintf(tmpstr,"kicktx on invalid port: %d",port);
    put_error(tmpstr);
  }
}

/* oe1smc */ 
static void switchback()
{
  char buf[9] ; 

  sprintf ( buf, "%c%c%c%c\n" , (char)255 , (char)255 , (char)0 , (char)0 ) ; 
  if ( tnc_to_kiss && (kisslink != -1) )
      {
        if (debug)
	  printf ( "trying to switch tnc back to hostmode \n" ) ;
        (void)((write ( kisslink, buf , strlen ( buf ) ) == -1) ? 0 : 1);
	/* printf ( buf ) ; */
      } ;
  exit_all() ;
  exit ( 0 ) ;
}

static void sigterm()
{
  terminated = 1;
  signal(SIGTERM, SIG_IGN);
}

static void sigint()
{
  terminated = 1;
}

static int exit_all()
{
  tray_shutdown();
  free(buffers);
  

  if (use_socket) {
    if (connected) {
      close(consockfd);
      connected = 0;
    }
    close(sockfd);
  }
  else {
    exit_console();
  }


  if (axip_active) {
    exit_axip();
  }
  if (kiss_active) {
    if (exit_kisslink()) {
      return(1);
    }
  }
  return(0);
}

/* the device is gone (USB unplugged, other end of the PTY closed, Bluetooth
 * out of range): close it, or select() reports it readable forever */
static void lost_kisslink(void)
{
  put_error("kisslink lost, trying to reopen it");
  if (pakratt232_enable)
    pakratt232_close(kisslink);
  else
    close(kisslink);
  kisslink = -1;
  kisslink_try = time(NULL);
}

/* try to reopen a lost link: once a second, or every 30 seconds for
 * Bluetooth, where a connect() to an absent device blocks for a while */
static void reopen_kisslink(void)
{
  time_t now;
  int failed;

  now = time(NULL);
  if ((now >= kisslink_try) &&
      (now - kisslink_try < (use_bluetooth ? 30 : 1))) return;
  if (pakratt232_enable) {
    kisslink = pakratt232_open(device,speed);
    failed = (kisslink == -1) || pakratt232_init(kisslink);
  }
  else
    failed = init_kisslink(device,speed,speedflag,1);
  kisslink_try = time(NULL);
  if (failed) {
    if (kisslink != -1) {
      if (pakratt232_enable)
        pakratt232_close(kisslink);
      else
        close(kisslink);
      kisslink = -1;
    }
    return;
  }
  put_error("kisslink reopened");
  if (pakratt232_enable) return;
  /* the TNC may have been without power: set its parameters again */
  send_kisscmd(CMD_TXDELAY,Tpar);
  send_kisscmd(CMD_SLOTTIME,Wpar);
  send_kisscmd(CMD_PERSIST,Ppar);
  send_kisscmd(CMD_TXTAIL,xTApar);
  send_kisscmd(CMD_FULLDUP,(damaok && fulldup_on_dama) ? 1 : Dpar);
}

/* read() returned len <= 0: is the link gone? With VMIN 0, a read of 0 from
 * a tty can also mean "no data", so ask poll() then. */
static int kisslink_gone(int len)
{
  struct pollfd pfd;

  if (len < 0)
    return((errno != EAGAIN) && (errno != EWOULDBLOCK) && (errno != EINTR));
  if (use_bluetooth) return(1);
  pfd.fd = kisslink;
  pfd.events = POLLIN;
  pfd.revents = 0;
  return((poll(&pfd,1,0) > 0) &&
         (pfd.revents & (POLLHUP|POLLERR|POLLNVAL)));
}

static void tray_quit(void)
{
  terminated = 1;
}

void dotokiss(void)
  {
  if ( tnc_to_kiss ) 
      {
        if (debug)
	  printf ( "trying to switch tnc to kiss \n" ) ;
        (void)((write ( kisslink, TTKISS , strlen ( TTKISS ) ) == -1) ? 0 : 1);
	/* printf ( TTKISS ) ; */
      } ; 
  } ; 


int main(int argc,char *argv[])
{
  int len;
  char buffer[1024];

  socklen_t clilen;
  int servlen;
  struct sockaddr_un serv_addr;
  struct sockaddr_un cli_addr;
  struct sockaddr *saddr;
  fd_set rmask;
  struct timeval timevalue;
  int max_fd;
  int count;

  int n, hdr_len;
  unsigned char buf[MAX_FRAME];
#ifdef __NetBSD__
  struct ip *ipptr;
#else
  struct iphdr *ipptr; 
#endif
  umask(0); /* don't filter file-permissions */

  buffers = (char *)malloc(BUFFERSIZE);
  if (buffers == NULL) {
    fprintf(stderr,"malloc for buffers failed\n");
    exit(1);
  }
    
  if (read_init_file(argc,argv)) {
    free(buffers);
    exit(1);
  }

  if (axip_active) {
    if (debug)
      printf("Use AXIP\n");
    if (init_axip()) {
      free(buffers);
      exit(1);
    }
  }
  if (kiss_active) {
    if (debug)
      printf("Use KISS\n");
    if (pakratt232_enable) {
      kisslink = pakratt232_open(device, speed);
      if (kisslink < 0 || pakratt232_init(kisslink)) {
        if (kisslink >= 0) pakratt232_close(kisslink);
        free(buffers);
        if (axip_active) exit_axip();
        exit(1);
      }
    } else if (init_kisslink(device,speed,speedflag,0)) {
      free(buffers);
      if (axip_active)
        exit_axip();
      exit(1);
    }
  }
  
  if (use_socket) {
    if (debug)
      printf("Use Socket\n");
    if (use_socket == 2) {
      saddr = build_sockaddr(tfkiss_socket,&servlen);
      if (!saddr) {
        printf("Invalid definition of socket address\n");
        free(buffers);
        if (axip_active)
          exit_axip();
        if (kiss_active)
          exit_kisslink();
        exit(1);
      }
    }
    else {
      bzero((char *) &serv_addr,sizeof(serv_addr));
      serv_addr.sun_family = AF_UNIX;
      strcpy(serv_addr.sun_path,tfkiss_socket);
      servlen = sizeof(serv_addr);
      saddr = (struct sockaddr *)&serv_addr;
    }
    
    if ((sockfd = socket(saddr->sa_family,SOCK_STREAM,0)) < 0) {
      printf("Can't open stream socket\n");
      free(buffers);
      if (axip_active)
        exit_axip();
      if (kiss_active)
        exit_kisslink();
      exit(1);
    }
    switch (saddr->sa_family) {
    case AF_UNIX:
      unlink(saddr->sa_data);
      break;
    case AF_INET:
      break;
    }

    if (bind(sockfd,saddr,servlen) < 0) {
      printf("Can't bind socket\n");
      free(buffers);
      if (axip_active)
        exit_axip();
      if (kiss_active)
        exit_kisslink();
      exit(1);
    }

    listen(sockfd,5);
    
    /* printf signon message */
    printf(SIG1);
    printf("%d",LINKNMBR);
    printf(SIG2);
    printf(SIG3);
    printf(SIG4);
    printf(SIG5);
    printf(SIG7);
    printf(SIG8);
    printf(SIG9);
    printf(SIG_D);
    printf(SIG6);

     if (!use_foreground && !debug && !use_terminal && fork() != 0)
       exit(0);

    if (debug)
      printf("Init ok\n");

     if (!use_foreground && !debug && !use_terminal) {
       close(0);
       close(1);
       close(2);
       (void)((chdir("/") == -1) ? 0 : 1);
       setsid();
       signal(SIGPIPE, SIG_IGN);
     }

   }
  else if (use_terminal) {
    init_console();
  } ;

  signal(SIGHUP, SIG_IGN);
  if (use_terminal) {
    signal(SIGINT, sigint);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
  }
  else {
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
  }
  signal(SIGTERM, sigterm);
  signal(SIGUSR1, switchback );  /* oe1smc */ 

  terminated = 0;
  connected = 0;
  magicn = 0;

  gettimeofday(&tv,&tz);
  tv_old = tv;
  tz_old = tz;

  sl2par();
  l2init();
  lxinit();
  tray_init(tray_quit);
  if (use_terminal) {
    /* print signon message */
    hputs(SIG1);
    hputud(LINKNMBR);
    hputs(SIG2);
    hputs(SIG3);
    hputs(SIG4);
    hputs(SIG5);
    hputs(SIG7);
    hputs(SIG8);
    hputs(SIG_D);
    hputs(SIG6);
  }
                                                            
  for (;;) {
    if (terminated) {
      break;
    }
    
    max_fd = 0;
    FD_ZERO(&rmask);
    if (tray_fd() >= 0) {
      FD_SET(tray_fd(), &rmask);
      if (tray_fd() >= max_fd)
        max_fd = tray_fd() + 1;
    }
    if (use_terminal) {
      FD_SET(0,&rmask);
      max_fd = 1;
    }
    if (axip_active) {
      if (ip_mode) {
        FD_SET(sock,&rmask);
        if (sock > max_fd - 1)
          max_fd = sock + 1;
      }
      if (udp_mode) {
        FD_SET(udpsock,&rmask);
        if (udpsock > max_fd - 1)
          max_fd = udpsock + 1;
      }
    }
    if (kiss_active && (kisslink == -1)) reopen_kisslink();
    if (kiss_active && (kisslink != -1)) {
      FD_SET(kisslink,&rmask);
      if (kisslink > max_fd -1)
        max_fd = kisslink + 1;
    }
    if (use_socket) {
      if (!connected) {
        FD_SET(sockfd,&rmask);
        if (sockfd > max_fd - 1) {
          max_fd = sockfd + 1;
        }
      }
      else {
        FD_SET(consockfd,&rmask);
        if (consockfd > max_fd - 1) {
          max_fd = consockfd + 1;
        }
      }
    }

/*&&&hb9xar: 10ms cycle gibt eine relativ hohe CPU Last. 
             Daher auf 100ms erh�ht.
    timevalue.tv_usec = 10000; */
    timevalue.tv_usec = 100000;
    timevalue.tv_sec = 0;
    count = select(max_fd,&rmask,(fd_set *) 0,
                   (fd_set *) 0,&timevalue);
    if (count == -1) {
      continue;
    }

    if (tray_fd() >= 0 && FD_ISSET(tray_fd(), &rmask))
      tray_process_events();

    if (use_terminal) {
      if (FD_ISSET(0,&rmask)) {
        if ((len = read(0,buffer,1024))) {
          host_to_queue(buffer,len);
        }
      }
    }
    if (axip_active) {
      if (udp_mode) {
        if (FD_ISSET(udpsock,&rmask)) {
          fromlen = sizeof from;
          n = recvfrom(udpsock,buf,MAX_FRAME,0,
                       (struct sockaddr *)&from,&fromlen);
          sprintf(helpstr,"udpdata from=%s port=%d l=%d",
                (char *)inet_ntoa(from.sin_addr),
                ntohs(from.sin_port),n);
          LOGL4(helpstr);
          if (n > 0) from_ip(buf,n);
        }
      } /* if udp_mode */

      if (ip_mode) {
        if (FD_ISSET(sock,&rmask)) {
          fromlen = sizeof from;
          n = recvfrom(sock,buf,MAX_FRAME,0,
                       (struct sockaddr *)&from,&fromlen);
#ifdef __NetBSD__
          ipptr = (struct ip *)buf;
          hdr_len = 4 * ipptr->ip_hl;
#else
          ipptr = (struct iphdr *)buf;
          hdr_len = 4 * ipptr->ihl;
#endif
          sprintf(helpstr,"ipdata from=%s l=%d, hl=%d",
                (char *)inet_ntoa(from.sin_addr),n,hdr_len);
          LOGL4(helpstr);
          if (n > hdr_len) from_ip(buf+hdr_len,n-hdr_len);
        }
      } /* if ip_mode */
    }
    if (kiss_active && (kisslink != -1)) {
      if (FD_ISSET(kisslink,&rmask)) {
        if (pakratt232_enable) {
          unsigned char ctl;
          size_t frame_len;
          int rc = pakratt232_read_frame(kisslink, &ctl,
                                          (unsigned char *)buffer,
                                          sizeof(buffer), &frame_len);
          if (rc > 0 && (ctl == 0x3f || (ctl & 0xf0) == 0x30)) {
            rx_port = 0;
            frame_to_l1(buffer, (int)frame_len);
          }
          else if ((rc == 0) && kisslink_gone(0)) {
            lost_kisslink();
          }
        } else if ((len = read(kisslink,buffer,1024)) > 0) {
          int hostmode_banner = 0;
          if (kam_active && !kam_mode_confirmed) {
            static const unsigned char expected_banner[] =
                {FEND, FEND, 'S', '0', '0', FEND};
            static const unsigned char hostmode_exit[] = {FEND, 'Q', FEND};
            for (int i = 0; i < len; ++i) {
              if (kam_host_probe_len < sizeof(kam_host_probe))
                kam_host_probe[kam_host_probe_len++] = (unsigned char)buffer[i];
              else {
                memmove(kam_host_probe, kam_host_probe + 1,
                        sizeof(kam_host_probe) - 1);
                kam_host_probe[sizeof(kam_host_probe) - 1] = (unsigned char)buffer[i];
              }
              if (kam_host_probe_len >= sizeof(expected_banner) &&
                  (unsigned char)buffer[i] == FEND) {
                unsigned char candidate[sizeof(expected_banner)];
                size_t have = kam_host_probe_len;
                if (have >= sizeof(candidate)) {
                  memcpy(candidate, kam_host_probe + have - sizeof(candidate), sizeof(candidate));
                  if (memcmp(candidate, expected_banner, sizeof(candidate)) == 0)
                    hostmode_banner = 1;
                }
              }
            }
            if (hostmode_banner) {
              if (write(kisslink, hostmode_exit, sizeof(hostmode_exit)) !=
                  (ssize_t)sizeof(hostmode_exit))
                put_error("Kantronics KAM: could not write host-mode exit frame");
              kam_host_probe_len = 0;
              if (debug)
                printf("Kantronics KAM: host mode banner detected; sent KISS exit sequence\n");
              continue;
            }
          }
          framedata_to_queue(buffer,len);
        }
        else if (kisslink_gone(len)) {
          lost_kisslink();
        }
      }
    }
    if (use_socket) {
      if (!connected) {
        if (FD_ISSET(sockfd,&rmask)) {
          clilen = sizeof(cli_addr);
          consockfd = accept(sockfd,(struct sockaddr *) &cli_addr,&clilen);
          if (consockfd < 0) {
            put_error("Accept error");
          }
          else {
            connected = 1;
          }
        }
      }
      else {
        if (FD_ISSET(consockfd,&rmask)) {
          len = read(consockfd,buffer,1024);
          if (debug)
            printf("ReadFromSocket Debug: buffer[0] = 0x%02X (%d)\n", (unsigned char)buffer[0], (unsigned char)buffer[0]);
          if ((len == -1) || (len == 0)) {
            close(consockfd);
            connected = 0;
          }
          else {
            host_to_queue(buffer,len);
          }
        }
      }
    }

    /* update ticker */
    gettimeofday(&tv,&tz);
    ticks = (((tv.tv_sec - tv_old.tv_sec) * 100) +
             ((tv.tv_usec - tv_old.tv_usec) / 10000));
    
    l2rx();

    newtic = ticks - oldtic;
    oldtic = ticks;
    l2timr(newtic);
                             
    l2tx();
    l2rest();
    lx();
    loops++;
    
    /* any frames to send? */
    if (tx_kick) {
      kissframe_to_tnc();
    }
  }

  if (exit_all())
    exit(1);
  else
    exit(0);
}
