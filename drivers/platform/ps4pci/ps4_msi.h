/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _PCI_PS4_MSI_H_
#define _PCI_PS4_MSI_H_

#define PCI_PS4_BAIKAL_VENDOR_ID              0x104D
#define PCI_PS4_BAIKAL_GLUE_DEVICE_ID         0x90DB
#define PCI_PS4_BAIKAL_FUNCTION_COUNT         8
#define PCI_PS4_BAIKAL_SUBFUNCTION_LIMIT      32

#define PCI_PS4_BAIKAL_ACK_WRITE              0x110084UL
#define PCI_PS4_BAIKAL_ACK_READ               0x110088UL

typedef struct _PCI_PS4_BAIKAL_INTERRUPT_ROUTE
{
    UCHAR DeviceNumber;
    UCHAR PciFunction;
    UCHAR BpcieFunction;
    UCHAR SubFunction;
} PCI_PS4_BAIKAL_INTERRUPT_ROUTE, *PPCI_PS4_BAIKAL_INTERRUPT_ROUTE;

static const PCI_PS4_BAIKAL_INTERRUPT_ROUTE PciPs4BaikalInterruptRoutes[] =
{
    { 20, 0, 0, 1 }, /* ACPI */
    { 20, 1, 1, 0 }, /* GbE */
    { 20, 2, 2, 0 }, /* standalone AHCI */
    { 20, 3, 3, 0 }, /* SDHCI */
    { 20, 4, 4, 3 }, /* BPCIE ICC */
    { 20, 5, 5, 0 }, /* DMAC0 */
    { 20, 6, 6, 1 }, /* SPM */
    { 20, 7, 7, 0 }, /* xHCI0 in the composite function */
    { 21, 0, 7, 2 }, /* synthetic xHCI1 view */
    { 21, 1, 7, 1 }  /* synthetic shared AHCI view */
};

static __inline const PCI_PS4_BAIKAL_INTERRUPT_ROUTE *
PciPs4BaikalFindInterruptRoute(
    _In_ UCHAR DeviceNumber,
    _In_ UCHAR PciFunction)
{
    ULONG Index;

    for (Index = 0;
         Index < RTL_NUMBER_OF(PciPs4BaikalInterruptRoutes);
         ++Index)
    {
        const PCI_PS4_BAIKAL_INTERRUPT_ROUTE *Route =
            &PciPs4BaikalInterruptRoutes[Index];

        if (Route->DeviceNumber == DeviceNumber &&
            Route->PciFunction == PciFunction)
        {
            return Route;
        }
    }

    return NULL;
}

#endif
