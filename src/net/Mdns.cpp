#include "Mdns.h"

#include <ESP8266WiFi.h>
#include <lwip/igmp.h>
#include <lwip/ip.h>
#include <lwip/netif.h>
#include <lwip/udp.h>

#include "MdnsAnswer.h"
#include "Wifi.h"

// Milliseconds from the start until the lamp answers to its name. For the first
// flash of a build that is not trusted yet: time to upload another one.
#ifndef LAMP_MDNS_DELAY_MS
#define LAMP_MDNS_DELAY_MS 0
#endif

namespace net::mdns
{
    namespace
    {
        constexpr const char* kCommonName = "smartlamp";

        udp_pcb* g_pcb = nullptr;
        // The station's interface, while the lamp is a member of the group. lwIP's
        // own, which is static and lives on without a connection and without
        // an address; so a membership is given up by it and not by the address
        // it had. What goes away with the station's mode is the SDK's half: a
        // group report sent after that crashes the lamp (Ota.cpp).
        netif* g_netif = nullptr;

        ip4_addr_t group()
        {
            ip4_addr_t g;
            IP4_ADDR(&g, 224, 0, 0, 251);
            return g;
        }

        // In the network stack's context, for every mDNS packet in the house.
        void onPacket(void*, udp_pcb* pcb, pbuf* p, const ip_addr_t* from, u16_t port)
        {
            uint8_t reply[kMaxReply];
            const char* const hosts[] = {wifi::networkName().c_str(), kCommonName};
            const bool legacy = port != kPort;
            // Not the ones that came over the access point: the address is not
            // reachable from there.
            size_t n = 0;
            if (ip_current_input_netif() == g_netif)
            {
                const auto* ip = reinterpret_cast<const uint8_t*>(&netif_ip4_addr(g_netif)->addr);
                n = answer(static_cast<const uint8_t*>(p->payload), p->len, hosts, 2, ip, legacy, reply);
            }

            if (n != 0)
            {
                if (pbuf* out = pbuf_alloc(PBUF_TRANSPORT, uint16_t(n), PBUF_RAM))
                {
                    pbuf_take(out, reply, uint16_t(n));
                    // To everybody, as mDNS has it, so that caches learn a new
                    // address; an ordinary resolver wants it for itself.
                    ip_addr_t to;
                    ip_addr_copy_from_ip4(to, group());
                    udp_sendto_if(pcb, out, legacy ? from : &to, port, g_netif);
                    pbuf_free(out);
                }
            }
            pbuf_free(p);
        }
    }

    void run(uint32_t nowMs)
    {
        constexpr uint32_t delayMs = LAMP_MDNS_DELAY_MS;
        if (g_pcb != nullptr || (delayMs != 0 && nowMs < delayMs)) return;

        const uint32_t address = WiFi.localIP().v4();
        netif* station = netif_list;
        while (station != nullptr && netif_ip4_addr(station)->addr != address) station = station->next;
        if (address == 0 || station == nullptr) return;

        udp_pcb* pcb = udp_new();
        if (pcb == nullptr) return;
        // The station alone: the access point comes and goes.
        const ip4_addr_t g = group();
        if (udp_bind(pcb, IP4_ADDR_ANY, kPort) != ERR_OK || igmp_joingroup_netif(station, &g) != ERR_OK)
        {
            udp_remove(pcb);
            return;
        }
        pcb->ttl = 255; // RFC 6762: others are dropped as not from this network
        udp_set_multicast_ttl(pcb, 255);
        g_pcb = pcb;
        g_netif = station;
        udp_recv(pcb, onPacket, nullptr);
    }

    void stop()
    {
        if (g_pcb == nullptr) return;
        udp_remove(g_pcb);
        g_pcb = nullptr;
        const ip4_addr_t g = group();
        igmp_leavegroup_netif(g_netif, &g);
        g_netif = nullptr;
    }
}
