#pragma once

#include "types.h"
#include "spinlock.h"

#define SN_MAX_PACKET 1518
#define SN_TX_RING_SIZE 8
#define SN_RX_RING_SIZE 8
#define SN_HW_TX_RING_SIZE 16
#define SN_HW_RX_RING_SIZE 16

#define SN_OK 0
#define SN_ERR_NOT_READY -1
#define SN_ERR_BAD_PACKET -2
#define SN_ERR_RING_FULL -3
#define SN_ERR_RING_EMPTY -4

struct sn_packet {
  int len;
  uchar data[SN_MAX_PACKET];
};

struct sn_stats {
  uint64 tx_packets;
  uint64 rx_packets;
  uint64 tx_dropped;
  uint64 rx_dropped;
  uint64 interrupts;
};

struct sn_device {
  struct spinlock lock;
  int initialized;
  int link_up;

  struct sn_packet tx_ring[SN_TX_RING_SIZE];
  int tx_head;
  int tx_tail;
  int tx_count;

  struct sn_packet rx_ring[SN_RX_RING_SIZE];
  int rx_head;
  int rx_tail;
  int rx_count;

  struct sn_stats stats;
};

void simplenetinit(void);
int simplenetsend(uchar *data, int len);
int simplenetrecv(uchar *dst, int maxlen);
void simplenetintr(void);
int simplenet_fake_input(uchar *data, int len);
struct sn_stats simplenetstats(void);
int simplenetselftest(void);
