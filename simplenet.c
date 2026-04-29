#include "types.h"
#include "defs.h"
#include "memlayout.h"
#include "x86.h"
#include "traps.h"
#include "spinlock.h"
#include "simplenet.h"

#define PCI_CONFIG_ADDR 0xcf8
#define PCI_CONFIG_DATA 0xcfc
#define PCI_VENDOR_INTEL 0x8086
#define PCI_DEVICE_E1000_82540EM 0x100e

#define E1000_CTRL   0x0000
#define E1000_STATUS 0x0008
#define E1000_ICR    0x00c0
#define E1000_IMS    0x00d0
#define E1000_RCTL   0x0100
#define E1000_TCTL   0x0400
#define E1000_TIPG   0x0410
#define E1000_RDBAL  0x2800
#define E1000_RDBAH  0x2804
#define E1000_RDLEN  0x2808
#define E1000_RDH    0x2810
#define E1000_RDT    0x2818
#define E1000_TDBAL  0x3800
#define E1000_TDBAH  0x3804
#define E1000_TDLEN  0x3808
#define E1000_TDH    0x3810
#define E1000_TDT    0x3818
#define E1000_RAL    0x5400
#define E1000_RAH    0x5404

#define E1000_TCTL_EN    0x00000002
#define E1000_TCTL_PSP   0x00000008
#define E1000_RCTL_EN    0x00000002
#define E1000_RCTL_BAM   0x00008000
#define E1000_RCTL_SECRC 0x04000000

#define E1000_TXD_CMD_EOP  0x01
#define E1000_TXD_CMD_IFCS 0x02
#define E1000_TXD_CMD_RS   0x08
#define E1000_TXD_STAT_DD  0x01
#define E1000_RXD_STAT_DD  0x01
#define E1000_RXD_STAT_EOP 0x02

#define ETH_TYPE_ARP  0x0806
#define ETH_TYPE_IPV4 0x0800
#define IP_PROTO_UDP 17

struct e1000_tx_desc {
  uint64 addr;
  ushort length;
  uchar cso;
  uchar cmd;
  uchar status;
  uchar css;
  ushort special;
} __attribute__((packed, aligned(16)));

struct e1000_rx_desc {
  uint64 addr;
  ushort length;
  ushort checksum;
  uchar status;
  uchar errors;
  ushort special;
} __attribute__((packed, aligned(16)));

static struct sn_device sn;
static volatile uint *e1000;
static int e1000_found;
static int tx_next;
static int rx_next;
static uchar local_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
static uchar local_ip[4] = {10, 0, 2, 15};
static uchar peer_ip[4] = {10, 0, 2, 2};
static uchar broadcast_mac[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

static struct e1000_tx_desc tx_desc[SN_HW_TX_RING_SIZE] __attribute__((aligned(16)));
static struct e1000_rx_desc rx_desc[SN_HW_RX_RING_SIZE] __attribute__((aligned(16)));
static uchar tx_bufs[SN_HW_TX_RING_SIZE][SN_MAX_PACKET] __attribute__((aligned(16)));
static uchar rx_bufs[SN_HW_RX_RING_SIZE][SN_MAX_PACKET] __attribute__((aligned(16)));

static int validpacket(uchar *data, int len);
static int enqueue_rx_locked(uchar *data, int len);

static void
copybytes(uchar *dst, uchar *src, int len)
{
  int i;

  for(i = 0; i < len; i++)
    dst[i] = src[i];
}

static void
zerobytes(uchar *dst, int len)
{
  int i;

  for(i = 0; i < len; i++)
    dst[i] = 0;
}

static void
put16(uchar *p, ushort v)
{
  p[0] = v >> 8;
  p[1] = v & 0xff;
}

static void
put32(uchar *p, uchar *v)
{
  p[0] = v[0];
  p[1] = v[1];
  p[2] = v[2];
  p[3] = v[3];
}

static ushort
ipchecksum(uchar *data, int len)
{
  uint sum = 0;
  int i;

  for(i = 0; i + 1 < len; i += 2)
    sum += ((uint)data[i] << 8) | data[i+1];
  if(len & 1)
    sum += ((uint)data[len-1] << 8);
  while(sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return ~sum;
}

static uint
pciaddr(int bus, int slot, int func, int off)
{
  return 0x80000000 | (bus << 16) | (slot << 11) | (func << 8) | (off & 0xfc);
}

static uint
pciread(int bus, int slot, int func, int off)
{
  outl(PCI_CONFIG_ADDR, pciaddr(bus, slot, func, off));
  return inl(PCI_CONFIG_DATA);
}

static void
pciwrite(int bus, int slot, int func, int off, uint val)
{
  outl(PCI_CONFIG_ADDR, pciaddr(bus, slot, func, off));
  outl(PCI_CONFIG_DATA, val);
}

static int
pcifind_e1000(int *busp, int *slotp, int *funcp)
{
  int bus, slot, func;
  uint id;

  for(bus = 0; bus < 256; bus++){
    for(slot = 0; slot < 32; slot++){
      for(func = 0; func < 8; func++){
        id = pciread(bus, slot, func, 0);
        if((id & 0xffff) == PCI_VENDOR_INTEL &&
           ((id >> 16) & 0xffff) == PCI_DEVICE_E1000_82540EM){
          *busp = bus;
          *slotp = slot;
          *funcp = func;
          return 1;
        }
      }
    }
  }
  return 0;
}

static uint
e1000read(uint reg)
{
  return e1000[reg/4];
}

static void
e1000write(uint reg, uint val)
{
  e1000[reg/4] = val;
}

static int
e1000transmit(uchar *data, int len)
{
  int i;
  struct e1000_tx_desc *d;

  if(!e1000_found)
    return SN_ERR_NOT_READY;

  d = &tx_desc[tx_next];
  for(i = 0; i < 1000000 && !(d->status & E1000_TXD_STAT_DD); i++)
    ;
  if(!(d->status & E1000_TXD_STAT_DD))
    return SN_ERR_RING_FULL;

  copybytes(tx_bufs[tx_next], data, len);
  d->addr = V2P(tx_bufs[tx_next]);
  d->length = len;
  d->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
  d->status = 0;

  tx_next = (tx_next + 1) % SN_HW_TX_RING_SIZE;
  e1000write(E1000_TDT, tx_next);
  return SN_OK;
}

static void
e1000pollrx_locked(void)
{
  struct e1000_rx_desc *d;

  if(!e1000_found)
    return;

  for(;;){
    d = &rx_desc[rx_next];
    if(!(d->status & E1000_RXD_STAT_DD))
      break;

    if((d->status & E1000_RXD_STAT_EOP) && d->length <= SN_MAX_PACKET)
      enqueue_rx_locked(rx_bufs[rx_next], d->length);
    else
      sn.stats.rx_dropped++;

    d->status = 0;
    e1000write(E1000_RDT, rx_next);
    rx_next = (rx_next + 1) % SN_HW_RX_RING_SIZE;
  }
}

static int
e1000init(void)
{
  int bus, slot, func, i;
  uint bar0, cmd;

  if(!pcifind_e1000(&bus, &slot, &func))
    return 0;

  bar0 = pciread(bus, slot, func, 0x10) & ~0xf;
  if(bar0 == 0)
    return 0;

  cmd = pciread(bus, slot, func, 0x04);
  cmd |= 0x0006; // memory space enable and bus mastering.
  pciwrite(bus, slot, func, 0x04, cmd);

  e1000 = (volatile uint*)p2v(bar0);

  e1000write(E1000_RAL, local_mac[0] | (local_mac[1] << 8) |
             (local_mac[2] << 16) | (local_mac[3] << 24));
  e1000write(E1000_RAH, local_mac[4] | (local_mac[5] << 8) | 0x80000000);

  zerobytes((uchar*)tx_desc, sizeof(tx_desc));
  zerobytes((uchar*)rx_desc, sizeof(rx_desc));
  for(i = 0; i < SN_HW_TX_RING_SIZE; i++){
    tx_desc[i].addr = V2P(tx_bufs[i]);
    tx_desc[i].status = E1000_TXD_STAT_DD;
  }
  for(i = 0; i < SN_HW_RX_RING_SIZE; i++){
    rx_desc[i].addr = V2P(rx_bufs[i]);
    rx_desc[i].status = 0;
  }

  tx_next = 0;
  rx_next = 0;

  e1000write(E1000_TDBAL, V2P(tx_desc));
  e1000write(E1000_TDBAH, 0);
  e1000write(E1000_TDLEN, sizeof(tx_desc));
  e1000write(E1000_TDH, 0);
  e1000write(E1000_TDT, 0);
  e1000write(E1000_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP |
             (0x10 << 4) | (0x40 << 12));
  e1000write(E1000_TIPG, 10 | (8 << 10) | (6 << 20));

  e1000write(E1000_RDBAL, V2P(rx_desc));
  e1000write(E1000_RDBAH, 0);
  e1000write(E1000_RDLEN, sizeof(rx_desc));
  e1000write(E1000_RDH, 0);
  e1000write(E1000_RDT, SN_HW_RX_RING_SIZE - 1);
  e1000write(E1000_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC);

  e1000read(E1000_ICR);
  e1000write(E1000_IMS, 0x1f6dc);
  ioapicenable(IRQ_E1000, 0);

  e1000_found = 1;
  return 1;
}

static int
validpacket(uchar *data, int len)
{
  return data != 0 && len > 0 && len <= SN_MAX_PACKET;
}

static int
enqueue_rx_locked(uchar *data, int len)
{
  struct sn_packet *pkt;

  if(sn.rx_count == SN_RX_RING_SIZE){
    sn.stats.rx_dropped++;
    return SN_ERR_RING_FULL;
  }

  pkt = &sn.rx_ring[sn.rx_tail];
  copybytes(pkt->data, data, len);
  pkt->len = len;
  sn.rx_tail = (sn.rx_tail + 1) % SN_RX_RING_SIZE;
  sn.rx_count++;
  sn.stats.rx_packets++;
  return SN_OK;
}

void
simplenetinit(void)
{
  initlock(&sn.lock, "simplenet");

  acquire(&sn.lock);
  sn.initialized = 1;
  sn.link_up = 1;
  sn.tx_head = sn.tx_tail = sn.tx_count = 0;
  sn.rx_head = sn.rx_tail = sn.rx_count = 0;
  sn.stats.tx_packets = 0;
  sn.stats.rx_packets = 0;
  sn.stats.tx_dropped = 0;
  sn.stats.rx_dropped = 0;
  sn.stats.interrupts = 0;
  release(&sn.lock);

  if(e1000init())
    cprintf("simplenet: Intel e1000 at %p, MAC %x:%x:%x:%x:%x:%x\n",
            e1000, local_mac[0], local_mac[1], local_mac[2],
            local_mac[3], local_mac[4], local_mac[5]);
  else
    cprintf("simplenet: e1000 not found, using simulated device path\n");
}

int
simplenetsend(uchar *data, int len)
{
  struct sn_packet *pkt;
  int r;

  if(!validpacket(data, len))
    return SN_ERR_BAD_PACKET;

  acquire(&sn.lock);

  if(!sn.initialized || !sn.link_up){
    release(&sn.lock);
    return SN_ERR_NOT_READY;
  }

  if(sn.tx_count == SN_TX_RING_SIZE){
    sn.stats.tx_dropped++;
    release(&sn.lock);
    return SN_ERR_RING_FULL;
  }

  pkt = &sn.tx_ring[sn.tx_tail];
  copybytes(pkt->data, data, len);
  pkt->len = len;
  sn.tx_tail = (sn.tx_tail + 1) % SN_TX_RING_SIZE;
  sn.tx_count++;

  r = e1000_found ? e1000transmit(data, len) : SN_OK;
  if(r == SN_OK){
    sn.tx_head = (sn.tx_head + 1) % SN_TX_RING_SIZE;
    sn.tx_count--;
    sn.stats.tx_packets++;
  } else {
    sn.stats.tx_dropped++;
  }

  release(&sn.lock);
  return r;
}

int
simplenet_fake_input(uchar *data, int len)
{
  int r;

  if(!validpacket(data, len))
    return SN_ERR_BAD_PACKET;

  acquire(&sn.lock);

  if(!sn.initialized || !sn.link_up){
    release(&sn.lock);
    return SN_ERR_NOT_READY;
  }

  r = enqueue_rx_locked(data, len);
  release(&sn.lock);
  return r;
}

void
simplenetintr(void)
{
  acquire(&sn.lock);
  sn.stats.interrupts++;
  if(e1000_found)
    e1000read(E1000_ICR);
  e1000pollrx_locked();
  release(&sn.lock);
}

int
simplenetrecv(uchar *dst, int maxlen)
{
  struct sn_packet *pkt;
  int len;

  acquire(&sn.lock);

  if(!sn.initialized || !sn.link_up){
    release(&sn.lock);
    return SN_ERR_NOT_READY;
  }

  e1000pollrx_locked();
  if(sn.rx_count == 0){
    release(&sn.lock);
    return SN_ERR_RING_EMPTY;
  }

  pkt = &sn.rx_ring[sn.rx_head];
  if(maxlen < pkt->len){
    release(&sn.lock);
    return SN_ERR_BAD_PACKET;
  }

  len = pkt->len;
  copybytes(dst, pkt->data, len);
  sn.rx_head = (sn.rx_head + 1) % SN_RX_RING_SIZE;
  sn.rx_count--;

  release(&sn.lock);
  return len;
}

struct sn_stats
simplenetstats(void)
{
  struct sn_stats out;

  acquire(&sn.lock);
  out = sn.stats;
  release(&sn.lock);

  return out;
}

int
simplenet_build_arp_request(uchar *buf)
{
  copybytes(buf, broadcast_mac, 6);
  copybytes(buf + 6, local_mac, 6);
  put16(buf + 12, ETH_TYPE_ARP);
  put16(buf + 14, 1);          // Ethernet
  put16(buf + 16, ETH_TYPE_IPV4);
  buf[18] = 6;
  buf[19] = 4;
  put16(buf + 20, 1);          // request
  copybytes(buf + 22, local_mac, 6);
  put32(buf + 28, local_ip);
  zerobytes(buf + 32, 6);
  put32(buf + 38, peer_ip);
  return 42;
}

int
simplenet_build_udp_packet(uchar *buf, uchar *payload, int payload_len)
{
  int ip_len;
  int udp_len;
  uchar *ip;
  uchar *udp;

  if(payload_len < 0 || payload_len > 512)
    return SN_ERR_BAD_PACKET;

  copybytes(buf, broadcast_mac, 6);
  copybytes(buf + 6, local_mac, 6);
  put16(buf + 12, ETH_TYPE_IPV4);

  ip = buf + 14;
  udp = buf + 34;
  udp_len = 8 + payload_len;
  ip_len = 20 + udp_len;

  zerobytes(ip, 20);
  ip[0] = 0x45;
  put16(ip + 2, ip_len);
  put16(ip + 4, 1);
  ip[8] = 64;
  ip[9] = IP_PROTO_UDP;
  put32(ip + 12, local_ip);
  put32(ip + 16, peer_ip);
  put16(ip + 10, ipchecksum(ip, 20));

  put16(udp + 0, 12345);
  put16(udp + 2, 12345);
  put16(udp + 4, udp_len);
  put16(udp + 6, 0);           // IPv4 UDP checksum is optional.
  copybytes(udp + 8, payload, payload_len);

  return 14 + ip_len;
}

int
simplenetselftest(void)
{
  uchar frame[SN_MAX_PACKET];
  uchar payload[14] = {'h','e','l','l','o',' ','f','r','o','m',' ','x','v','6'};
  uchar ping[4] = {'p', 'i', 'n', 'g'};
  uchar out[SN_MAX_PACKET];
  struct sn_stats st;
  int i;
  int n;
  int matched;

  if(e1000_found){
    n = simplenet_build_arp_request(frame);
    if(simplenetsend(frame, n) != SN_OK)
      return -10;
    n = simplenet_build_udp_packet(frame, payload, sizeof(payload));
    if(simplenetsend(frame, n) != SN_OK)
      return -11;
  }

  if(simplenetsend(ping, sizeof(ping)) != SN_OK)
    return -1;
  if(simplenet_fake_input(ping, sizeof(ping)) != SN_OK)
    return -2;
  matched = 0;
  for(;;){
    n = simplenetrecv(out, sizeof(out));
    if(n == SN_ERR_RING_EMPTY)
      break;
    if(n < 0)
      return -3;
    if(n == sizeof(ping)){
      matched = 1;
      for(i = 0; i < n; i++){
        if(out[i] != ping[i])
          matched = 0;
      }
      if(matched)
        break;
    }
  }
  if(!matched)
    return -4;
  if(simplenetrecv(out, sizeof(out)) != SN_ERR_RING_EMPTY)
    return -5;

  simplenetintr();
  st = simplenetstats();
  if(st.tx_packets < 1 || st.rx_packets < 1 || st.interrupts < 1)
    return -6;
  if(e1000_found && st.tx_packets < 3)
    return -7;

  return 0;
}
