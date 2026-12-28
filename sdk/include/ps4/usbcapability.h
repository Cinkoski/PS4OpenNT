/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _PS4_USBCAPABILITY_H_
#define _PS4_USBCAPABILITY_H_

/*
 * Private USBD_QueryUsbCapability type. It returns a ULONG: the longest bulk
 * transfer, in bytes, that the host controller takes in one URB.
 */
static const GUID GUID_PS4_USB_CAPABILITY_BULK_TRANSFER_LIMIT =
{ 0x3c1f6b52, 0x0d7e, 0x4e19, { 0x9a, 0x44, 0x71, 0xc8, 0x2e, 0x5b, 0xd3, 0x06 } };

#endif
