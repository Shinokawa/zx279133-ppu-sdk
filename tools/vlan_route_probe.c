/* SPDX-License-Identifier: MIT */
/* Two isolated IPv4/UDP test endpoints on one dedicated Ethernet trunk. */
#include <arpa/inet.h>
#include <pcap/pcap.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { FRAME_SIZE = 62, TAG_OFFSET = 14, IP_OFFSET = 18, UDP_OFFSET = 38, DATA_OFFSET = 46 };

struct endpoint {
    uint16_t vlan;
    uint16_t port;
    uint8_t mac[6];
    uint8_t ip[4];
};

#ifndef SGLAB_PORT_A
#define SGLAB_PORT_A 41331
#endif
#ifndef SGLAB_PORT_B
#define SGLAB_PORT_B 41332
#endif

static const struct endpoint endpoints[2] = {
    {331, SGLAB_PORT_A, {2, 0, 0, 0, 0xab, 0x31}, {198, 18, 133, 2}},
    {332, SGLAB_PORT_B, {2, 0, 0, 0, 0xab, 0x32}, {198, 18, 134, 2}}
};

static void put16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value >> 8);
    bytes[1] = (uint8_t)value;
}

static uint16_t get16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] << 8 | bytes[1]);
}

static uint16_t ipv4_checksum(const uint8_t *header)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < 20; i += 2)
        sum += get16(header + i);
    sum = (sum & 0xffffu) + (sum >> 16);
    sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)~sum;
}

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

static void make_frame(uint8_t frame[FRAME_SIZE], const uint8_t router[6],
                       const struct endpoint *from, const struct endpoint *to,
                       uint32_t cookie, uint16_t sequence, unsigned int pcp)
{
    memset(frame, 0, FRAME_SIZE);
    memcpy(frame, router, 6);
    memcpy(frame + 6, from->mac, 6);
    put16(frame + 12, 0x8100);
    put16(frame + TAG_OFFSET, (uint16_t)((pcp << 13) | from->vlan));
    put16(frame + 16, 0x0800);
    uint8_t *ip = frame + IP_OFFSET;
    ip[0] = 0x45;
    put16(ip + 2, FRAME_SIZE - IP_OFFSET);
    put16(ip + 4, sequence);
    ip[8] = 64;
    ip[9] = 17;
    memcpy(ip + 12, from->ip, 4);
    memcpy(ip + 16, to->ip, 4);
    put16(ip + 10, ipv4_checksum(ip));
    put16(frame + UDP_OFFSET, from->port);
    put16(frame + UDP_OFFSET + 2, to->port);
    put16(frame + UDP_OFFSET + 4, FRAME_SIZE - UDP_OFFSET);
    memcpy(frame + DATA_OFFSET, "SG350H-LAB", 10);
    uint32_t network_cookie = htonl(cookie);
    memcpy(frame + DATA_OFFSET + 10, &network_cookie, sizeof(network_cookie));
    put16(frame + DATA_OFFSET + 14, sequence);
}

static int matches(const uint8_t *packet, size_t length, const uint8_t *sent,
                   const struct endpoint *to)
{
    return length >= FRAME_SIZE && memcmp(packet, to->mac, 6) == 0 &&
        get16(packet + 12) == 0x8100 && (get16(packet + TAG_OFFSET) & 0xfff) == to->vlan &&
        get16(packet + 16) == 0x0800 && packet[IP_OFFSET] == 0x45 &&
        packet[IP_OFFSET + 8] == 63 && packet[IP_OFFSET + 9] == 17 &&
        memcmp(packet + IP_OFFSET + 12, sent + IP_OFFSET + 12, 8) == 0 &&
        memcmp(packet + UDP_OFFSET, sent + UDP_OFFSET, 4) == 0 &&
        memcmp(packet + DATA_OFFSET, sent + DATA_OFFSET, FRAME_SIZE - DATA_OFFSET) == 0;
}

int main(int argc, char **argv)
{
    unsigned int mac[6];
    if ((argc < 3 || argc > 5) || strlen(argv[2]) != 17 ||
        sscanf(argv[2], "%2x:%2x:%2x:%2x:%2x:%2x",
               &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) {
        fprintf(stderr, "Usage: %s ETHERNET_INTERFACE ROUTER_MAC [331|332 [PCP]]\n", argv[0]);
        return 2;
    }
    const int direction = argc == 3 ? -1 : strcmp(argv[3], "331") == 0 ? 0 :
        strcmp(argv[3], "332") == 0 ? 1 : -2;
    if (direction == -2) {
        fprintf(stderr, "Choose source VLAN 331 or 332.\n");
        return 2;
    }
    if (argc == 5 && (strlen(argv[4]) != 1 || argv[4][0] < '0' || argv[4][0] > '7')) {
        fprintf(stderr, "Choose an 802.1p priority from 0 to 7.\n");
        return 2;
    }
    const unsigned int pcp = argc == 5 ? (unsigned int)(argv[4][0] - '0') : 0;
    uint8_t router[6];
    for (size_t i = 0; i < 6; i++)
        router[i] = (uint8_t)mac[i];
    char error[PCAP_ERRBUF_SIZE];
    pcap_t *pcap = pcap_create(argv[1], error);
    if (!pcap) {
        fprintf(stderr, "%s\n", error);
        return 2;
    }
    if (pcap_set_snaplen(pcap, 256) || pcap_set_promisc(pcap, 1) ||
        pcap_set_timeout(pcap, 20) || pcap_set_immediate_mode(pcap, 1) ||
        pcap_activate(pcap) < 0 || pcap_datalink(pcap) != DLT_EN10MB ||
        pcap_setnonblock(pcap, 1, error) < 0) {
        fprintf(stderr, "Cannot open Ethernet capture: %s\n", pcap_geterr(pcap));
        pcap_close(pcap);
        return 2;
    }
    const uint32_t cookie = arc4random();
    unsigned int replies[2] = {0, 0};
    const uint16_t total = direction < 0 ? 20 : 10;
    for (uint16_t n = 0; n < total; n++) {
        unsigned int a = direction < 0 ? n % 2 : (unsigned int)direction;
        const struct endpoint *from = &endpoints[a];
        const struct endpoint *to = &endpoints[1 - a];
        uint8_t frame[FRAME_SIZE];
        make_frame(frame, router, from, to, cookie, n, pcp);
        if (pcap_inject(pcap, frame, sizeof(frame)) != sizeof(frame)) {
            fprintf(stderr, "Send failed: %s\n", pcap_geterr(pcap));
            pcap_close(pcap);
            return 2;
        }
        const double deadline = now() + 0.20;
        while (now() < deadline) {
            struct pcap_pkthdr *header;
            const uint8_t *packet;
            int ready = pcap_next_ex(pcap, &header, &packet);
            if (ready < 0) {
                fprintf(stderr, "Capture failed: %s\n", pcap_geterr(pcap));
                pcap_close(pcap);
                return 2;
            }
            if (ready == 1 && matches(packet, header->caplen, frame, to)) {
                replies[a]++;
                break;
            }
            if (!ready)
                usleep(1000);
        }
    }
    pcap_close(pcap);
    for (unsigned int i = 0; i < 2; i++) {
        if (direction < 0 || (unsigned int)direction == i)
            printf("VLAN %u -> VLAN %u: %u/10 packets, TTL 63, sent PCP %u\n",
                   endpoints[i].vlan, endpoints[1 - i].vlan, replies[i], pcp);
    }
    return replies[0] + replies[1] == total ? 0 : 1;
}
