// The USB link (part C1, DOC-40 section 4). Built only with libusb-1.0 (PNOU_HAVE_LIBUSB).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "link.h"

struct UsbLinkOptions {
	uint16_t vid = PNOU_USB_VID;          // WIRE-03
	uint16_t pid = PNOU_USB_PID_DEFAULT;  // --pid (Q-01)
	int bus = -1;                         // --device <bus>:<address>; -1 = first device found
	int address = -1;
};

std::unique_ptr<Link> make_usb_link(const UsbLinkOptions &options, std::string *error);
