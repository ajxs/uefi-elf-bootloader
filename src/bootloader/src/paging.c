/**
 * @file paging.c
 * @author ajxs
 * @date 2024
 * @brief x86-64 paging functionality.
 * Sets up 4-level x86-64 page tables for position-independent kernel loading.
 * The page tables identity-map physical memory so the bootloader's own code
 * remains valid after switching CR3, and remap the kernel's virtual address
 * range to wherever the kernel was physically loaded.
 */

#include <efi.h>
#include <efilib.h>

#include <bootloader.h>
#include <debug.h>
#include <error.h>
#include <paging.h>


EFI_STATUS setup_kernel_paging(
	IN EFI_PHYSICAL_ADDRESS kernel_physical_base,
	IN EFI_VIRTUAL_ADDRESS kernel_virtual_base,
	IN UINTN kernel_image_size,
	OUT EFI_PHYSICAL_ADDRESS* pml4_address)
{
	/** Program status. */
	EFI_STATUS status;
	/** Physical memory for all page table allocations. */
	EFI_PHYSICAL_ADDRESS pt_memory = 0;
	/** Pointer to the PML4 table. */
	UINT64* pml4 = NULL;
	/** Pointer to the single PDPT (covering 0 to 512GB). */
	UINT64* pdpt = NULL;
	/**
	 * Pointer to the base of the PD array.
	 * The PDs are contiguous, so this is indexed as one flat array of 2MB
	 * entries: entry N maps physical/virtual address (N << PD_INDEX_SHIFT).
	 */
	UINT64* pds = NULL;
	/** Pointer to the base of the PT array (for kernel pages). */
	UINT64* pts = NULL;
	/** Number of PDs required for the identity map (one per GB). */
	const UINTN n_pds = IDENTITY_MAP_SIZE >> PDPT_INDEX_SHIFT;
	/** Flat PD array index of the 2MB region containing the kernel's start. */
	const UINTN kernel_pd_start = kernel_virtual_base >> PD_INDEX_SHIFT;
	/** Flat PD array index of the 2MB region containing the kernel's end. */
	const UINTN kernel_pd_end =
		(kernel_virtual_base + kernel_image_size - 1) >> PD_INDEX_SHIFT;
	/** Number of 4KB page tables needed to cover the kernel's virtual range. */
	const UINTN n_kernel_pts = kernel_pd_end - kernel_pd_start + 1;
	/**
	 * Total pages to allocate:
	 *   1  PML4
	 *   1  PDPT
	 *   n_pds  PDs  (one per GB of identity map)
	 *   n_kernel_pts PTs  (4KB pages for the kernel range)
	 */
	const UINTN n_total_pages = 1 + 1 + n_pds + n_kernel_pts;
	/** Value of the CR4 control register. */
	UINT64 cr4 = 0;

	// These tables are 4-level. Under 5-level paging the CPU would misread
	// them when CR3 is written, and paging mode can't be changed from here.
	__asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
	if(cr4 & CR4_LA57) {
		debug_print_line(L"Fatal Error: 5-level paging is not supported\n");
		return EFI_UNSUPPORTED;
	}

	#ifdef DEBUG
		debug_print_line(
			L"Debug: Setting up page tables.\n"
			L"  Kernel physical base: 0x%llx\n"
			L"  Kernel virtual base:  0x%llx\n"
			L"  Kernel image size:    0x%llx\n"
			L"  n_pds:                %llu\n"
			L"  n_kernel_pts:         %llu\n",
			kernel_physical_base,
			kernel_virtual_base,
			(UINT64)kernel_image_size,
			(UINT64)n_pds,
			(UINT64)n_kernel_pts
		);
	#endif

	// The kernel's PD entries live in the identity map's PDs, so the kernel must
	// be linked inside the identity-mapped range (e.g. not a higher-half kernel).
	if(kernel_virtual_base + kernel_image_size > IDENTITY_MAP_SIZE) {
		debug_print_line(L"Fatal Error: Kernel must be linked below "
			L"virtual address 0x%llx\n", IDENTITY_MAP_SIZE);
		return EFI_UNSUPPORTED;
	}

	// Allocate all page table memory as a single contiguous block.
	status = uefi_call_wrapper(gBS->AllocatePages, 4,
		AllocateAnyPages, EfiLoaderData, n_total_pages, &pt_memory);
	if(check_for_fatal_error(status, L"Error allocating page table memory")) {
		return status;
	}

	// Zero the entire allocation so all entries start as not-present.
	uefi_call_wrapper(gBS->SetMem, 3,
		(VOID*)pt_memory, n_total_pages * EFI_PAGE_SIZE, 0);

	// Assign each table to its slot within the allocation.
	pml4 = (UINT64*)pt_memory;
	pdpt = (UINT64*)(pt_memory + 1 * EFI_PAGE_SIZE);
	pds  = (UINT64*)(pt_memory + 2 * EFI_PAGE_SIZE);
	// PTs are placed immediately after all PDs.
	pts  = (UINT64*)(pt_memory + (2 + n_pds) * EFI_PAGE_SIZE);

	// Wire PML4[0] to the PDPT (covers the full 0 – 512GB range).
	pml4[0] = (UINT64)pdpt | PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE;

	// Wire each PDPT entry to its corresponding PD.
	UINTN i = 0;
	for(i = 0; i < n_pds; i++) {
		UINT64* const pd = pds + (i * PAGE_TABLE_ENTRIES);
		pdpt[i] = (UINT64)pd | PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE;
	}

	// Identity-map all PD entries as 2MB large pages.
	for(i = 0; i < n_pds * PAGE_TABLE_ENTRIES; i++) {
		pds[i] = ((UINT64)i << PD_INDEX_SHIFT) |
			PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE | PAGE_FLAG_LARGE;
	}

	// Override the 2MB PD entries that contain the kernel's virtual range.
	// These entries are replaced with 4KB PTs that remap kernel pages to
	// the actual physical location, and identity-map the remaining pages.
	// @note: this hides the identity mapping of the physical memory at the
	// kernel's virtual addresses. Anything UEFI placed there (e.g. the memory
	// map) is unreachable after the CR3 switch. Link the kernel in the higher
	// half if this becomes a problem.
	UINTN kpt_i = 0;
	for(kpt_i = 0; kpt_i < n_kernel_pts; kpt_i++) {
		const UINTN pd_i = kernel_pd_start + kpt_i;
		UINT64* const pt = pts + (kpt_i * PAGE_TABLE_ENTRIES);

		// Replace the 2MB large-page entry with a pointer to the PT.
		pds[pd_i] = (UINT64)pt | PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE;

		// Virtual base of this 2MB region.
		const EFI_VIRTUAL_ADDRESS region_base = (UINT64)pd_i << PD_INDEX_SHIFT;

		// Fill each 4KB PT entry for this 2MB region.
		UINTN pt_i = 0;
		for(pt_i = 0; pt_i < PAGE_TABLE_ENTRIES; pt_i++) {
			const EFI_VIRTUAL_ADDRESS page_virt =
				region_base + ((UINT64)pt_i << PT_INDEX_SHIFT);

			/** Physical address this page maps to. */
			EFI_PHYSICAL_ADDRESS page_phys = 0;

			if(page_virt >= kernel_virtual_base &&
				page_virt < kernel_virtual_base + kernel_image_size) {
				// Kernel page: map to actual physical location. The loader lays
				// segments out by p_vaddr, so the offset is the same for every page.
				page_phys = kernel_physical_base +
					(page_virt - kernel_virtual_base);
			} else {
				// Non-kernel page in this region: identity map.
				page_phys = page_virt;
			}

			pt[pt_i] = page_phys | PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE;
		}
	}

	*pml4_address = (EFI_PHYSICAL_ADDRESS)pml4;

	#ifdef DEBUG
		debug_print_line(L"Debug: Page tables ready. PML4 at: '0x%llx'\n",
			*pml4_address);
	#endif

	return EFI_SUCCESS;
}
