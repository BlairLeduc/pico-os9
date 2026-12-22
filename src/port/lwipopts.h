/* lwipopts.h — lwIP for M11 (design.md §7): no OS, polled from Core 1, IPv4, TCP and
 * DNS. Its memory is all here, in SRAM, and none of it is malloc's. */
#ifndef PICO_OS9_LWIPOPTS_H
#define PICO_OS9_LWIPOPTS_H

#define NO_SYS                      1
#define LWIP_SOCKET                 0
#define LWIP_NETCONN                0
#define SYS_LIGHTWEIGHT_PROT        0 /* Core 1 alone, and never from an interrupt */

#define MEM_LIBC_MALLOC             0
#define MEM_ALIGNMENT               4
#define MEM_SIZE                    8000
#define MEMP_NUM_TCP_PCB            9 /* 4 channels, 4 callers waiting, 1 to spare */
#define MEMP_NUM_TCP_PCB_LISTEN     6 /* 4 listens, and net.c's 2 for measuring */
#define MEMP_NUM_TCP_SEG            32
#define PBUF_POOL_SIZE              16

#define TCP_MSS                     1024
#define TCP_WND                     (2 * TCP_MSS) /* net.c's receive ring: what comes always fits */
#define TCP_SND_BUF                 (4 * TCP_MSS)
#define TCP_SND_QUEUELEN            16
#define LWIP_TCP_KEEPALIVE          1
#define SO_REUSE                    1 /* a port just hung up on can be listened on again */

#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    0 /* it takes seconds to look for another with our address */
#define LWIP_DNS                    1
#define LWIP_ICMP                   1
#define LWIP_RAW                    0
#define LWIP_NETIF_HOSTNAME         1
#define LWIP_CHKSUM_ALGORITHM       3
#define LWIP_STATS                  0

#endif /* PICO_OS9_LWIPOPTS_H */
