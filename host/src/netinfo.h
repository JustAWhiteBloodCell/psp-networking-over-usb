// Host network values for the HELLO reply (DOC-40 section 5.1).
#pragma once

#include <cstdint>
#include <string>

struct HostNetInfo {
	uint32_t ip = 0;       // All in network order.
	uint32_t netmask = 0;
	uint32_t gateway = 0;
	uint32_t dns1 = 0;
	uint32_t dns2 = 0;
	std::string hostName;
};

// Finds the primary IPv4 address (the source address of a route to the internet). No packet is sent.
HostNetInfo netinfo_query();
std::string ip_to_string(uint32_t netOrder);
bool ip_from_string(const std::string &s, uint32_t *netOrder);
