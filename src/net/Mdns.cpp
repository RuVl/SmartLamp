#include "Mdns.h"

#include <lwip/igmp.h>
#include <lwip/ip.h>
#include <lwip/udp.h>

#include "MdnsAnswer.h"

namespace net::mdns
{
    namespace
    {
        constexpr const char* kCommonName = "smartlamp";

        udp_pcb* g_pcb = nullptr;
        String g_name;
        ip4_addr_t g_address{};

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
            const char* const hosts[] = {g_name.c_str(), kCommonName};
            const auto* ip = reinterpret_cast<const uint8_t*>(&g_address.addr);
            const bool legacy = port != kPort;
            // Not the ones that came over the access point: the address is not
            // reachable from there.
            const netif* in = ip_current_input_netif();
            size_t n = 0;
            if (in != nullptr && ip4_addr_cmp(netif_ip4_addr(in), &g_address))
                n = answer(static_cast<const uint8_t*>(p->payload), p->len, hosts, 2, ip, legacy, reply);

            if (n != 0)
            {
                if (pbuf* out = pbuf_alloc(PBUF_TRANSPORT, uint16_t(n), PBUF_RAM))
                {
                    pbuf_take(out, reply, uint16_t(n));
                    // To everybody, as mDNS has it, so that caches learn a new
                    // address; an ordinary resolver wants it for itself.
                    ip_addr_t to;
                    ip_addr_copy_from_ip4(to, group());
                    udp_sendto_if(pcb, out, legacy ? from : &to, port, const_cast<netif*>(in));
                    pbuf_free(out);
                }
            }
            pbuf_free(p);
        }
    }

    void start(const String& name, IPAddress address)
    {
        stop();
        g_name = name;
        g_address.addr = address.v4();
        g_pcb = udp_new();
        if (g_pcb == nullptr) return;
        // The station alone, by its address: a membership on the access point
        // outlives it and crashes the lamp (Ota.cpp).
        const ip4_addr_t g = group();
        if (udp_bind(g_pcb, IP4_ADDR_ANY, kPort) != ERR_OK || igmp_joingroup(&g_address, &g) != ERR_OK)
        {
            udp_remove(g_pcb);
            g_pcb = nullptr;
            return;
        }
        g_pcb->ttl = 255; // RFC 6762: others are dropped as not from this network
        udp_set_multicast_ttl(g_pcb, 255);
        udp_recv(g_pcb, onPacket, nullptr);
    }

    void stop()
    {
        if (g_pcb == nullptr) return;
        udp_remove(g_pcb);
        g_pcb = nullptr;
        const ip4_addr_t g = group();
        igmp_leavegroup(&g_address, &g);
    }
}
