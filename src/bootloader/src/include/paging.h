/**
 * @file paging.h
 * @author ajxs
 * @date 2024
 * @brief x86-64 paging functionality.
 * Contains definitions and declarations for setting up x86-64 4-level page
 * tables in the bootloader, to support position-independent kernel loading.
 */

#ifndef BOOTLOADER_PAGING_H
#define BOOTLOADER_PAGING_H 1

#include <efi.h>
#include <efilib.h>

/** Page table entry flag: Entry is present. */
#define PAGE_FLAG_PRESENT    0x1ULL
/** Page table entry flag: Page is writable. */
#define PAGE_FLAG_WRITE      0x2ULL
/**
 * Page table entry flag: Page Size.
 * When set in a PD entry, creates a 2MB large page instead of pointing to a PT.
 */
#define PAGE_FLAG_LARGE      0x80ULL

/** CR4 flag: 5-level paging is enabled. */
#define CR4_LA57             (1ULL << 12)

/** Bit shift for the PT index within a virtual address. */
#define PT_INDEX_SHIFT       12
/** Bit shift for the PD index within a virtual address. */
#define PD_INDEX_SHIFT       21
/** Bit shift for the PDPT index within a virtual address. */
#define PDPT_INDEX_SHIFT     30
/** Bit shift for the PML4 index within a virtual address. */
#define PML4_INDEX_SHIFT     39

/** Number of entries in each page table. */
#define PAGE_TABLE_ENTRIES   512

/**
 * The amount of physical memory to identity-map, in bytes.
 * 512GB is all that one PDPT maps. It covers RAM and MMIO on typical machines,
 * including framebuffers placed above 4GB. It costs 2MB of page tables.
 */
#define IDENTITY_MAP_SIZE    0x8000000000ULL

/**
 * @brief Sets up the page tables for the kernel.
 * Builds a 4-level page table hierarchy that:
 *   1. Identity-maps the first IDENTITY_MAP_SIZE bytes of physical memory
 *      using 2MB large pages, so that bootloader code and UEFI data structures
 *      remain accessible after switching CR3.
 *   2. Remaps the kernel's virtual address range to the physical location where
 *      the kernel was loaded, using 4KB pages, overriding the identity map for
 *      that region.
 * All page table memory is allocated before ExitBootServices is called.
 * The returned PML4 address should be written to CR3 after ExitBootServices.
 * @param[in]  kernel_physical_base  Physical address where the kernel was loaded.
 * @param[in]  kernel_virtual_base   Virtual base address the kernel was linked at.
 * @param[in]  kernel_image_size     Total size of the kernel image in bytes,
 *                                   from the first to the last loadable segment.
 * @param[out] pml4_address          Physical address of the PML4 table.
 * @return The program status.
 * @retval EFI_SUCCESS     If the function executed successfully.
 * @retval EFI_UNSUPPORTED If the kernel is not linked below IDENTITY_MAP_SIZE,
 *                         or the firmware has enabled 5-level paging.
 * @retval other           Any other value is an EFI error code.
 */
EFI_STATUS setup_kernel_paging(
	IN EFI_PHYSICAL_ADDRESS kernel_physical_base,
	IN EFI_VIRTUAL_ADDRESS kernel_virtual_base,
	IN UINTN kernel_image_size,
	OUT EFI_PHYSICAL_ADDRESS* pml4_address
);

#endif
