/**
 * @file loader.c
 * @author ajxs
 * @date Aug 2019
 * @brief Functionality for loading the Kernel executable.
 * Contains functionality for loading the Kernel ELF executable.
 */

#include <efi.h>
#include <efilib.h>

#include <bootloader.h>
#include <debug.h>
#include <elf.h>
#include <error.h>
#include <loader.h>
#include <serial.h>

/**
 * Whether to prompt, and wait for user input before rebooting in the case
 * of an unrecoverable error.
 */
#define PROMPT_FOR_INPUT_BEFORE_REBOOT_ON_FATAL_ERROR 1

/**
 * @brief Determines the virtual address range spanned by the loadable
 * segments in the kernel image.
 * This is used to determine how much memory to allocate for the kernel image,
 * and where to map it in virtual memory.
 * @param[in]  kernel_program_headers_buffer  Buffer containing the kernel's
 * program headers.
 * @param[in]  n_program_headers    Number of program headers in the buffer.
 * @param[out] min_vaddr            Minimum vAddr of the loadable segments,
 *                                  rounded down to a page boundary.
 * @param[out] max_vaddr_end        Maximum vAddr end of the loadable segments.
 * @return The program status.
 * @retval EFI_SUCCESS    If the function executed successfully.
 * @retval EFI_NOT_FOUND  If the image has no loadable segments.
 */
static EFI_STATUS get_address_range_of_loadable_segments(
	IN Elf64_Phdr* const kernel_program_headers_buffer,
	IN UINT16 const n_program_headers,
	OUT EFI_VIRTUAL_ADDRESS* min_vaddr,
	OUT EFI_VIRTUAL_ADDRESS* max_vaddr_end)
{
	/** Program section iterator. */
	UINTN p = 0;

	*min_vaddr     = 0xFFFFFFFFFFFFFFFFULL;
	*max_vaddr_end = 0;

	Elf64_Phdr* program_headers = kernel_program_headers_buffer;

	// Iterate over all program headers, finding the minimum and maximum virtual
	// addresses of all loadable segments.
	for(p = 0; p < n_program_headers; p++) {
		if(program_headers[p].p_type == PT_LOAD) {
			if(program_headers[p].p_vaddr < *min_vaddr) {
				*min_vaddr = program_headers[p].p_vaddr;
			}

			if(program_headers[p].p_vaddr + program_headers[p].p_memsz > *max_vaddr_end) {
				*max_vaddr_end = program_headers[p].p_vaddr + program_headers[p].p_memsz;
			}
		}
	}

	// If no loadable segments were found, report an error.
	if(*min_vaddr == 0xFFFFFFFFFFFFFFFFULL) {
		debug_print_line(
			L"Fatal Error: No loadable program segments found in Kernel image\n"
		);

		return EFI_NOT_FOUND;
	}

	// The start of the allocation is page aligned, so the virtual base must be
	// as well, or the page tables would map the kernel at the wrong offset.
	*min_vaddr &= ~(EFI_VIRTUAL_ADDRESS)EFI_PAGE_MASK;

	return EFI_SUCCESS;
}

static EFI_STATUS validate_kernel_image_is_loadable(UINT8* elf_identity_buffer)
{
	if(elf_identity_buffer[EI_CLASS] == ELF_FILE_CLASS_32) {
		debug_print_line(L"Fatal Error: 32-bit executable not supported\n");

		return EFI_UNSUPPORTED;
	} else if(elf_identity_buffer[EI_CLASS] == ELF_FILE_CLASS_64) {
		#ifdef DEBUG
			debug_print_line(L"Debug: Found 64bit executable\n");
		#endif
	} else {
		debug_print_line(L"Fatal Error: Invalid executable\n");

		return EFI_UNSUPPORTED;
	}

	if(elf_identity_buffer[EI_DATA] != 1) {
		debug_print_line(L"Fatal Error: Only LSB ELF executables supported\n");

		return EFI_INCOMPATIBLE_VERSION;
	}

	return EFI_SUCCESS;
}

/**
 * load_segment
 */
EFI_STATUS load_segment(
	IN EFI_FILE* const kernel_img_file,
	IN EFI_PHYSICAL_ADDRESS const segment_file_offset,
	IN UINTN const segment_file_size,
	IN UINTN const segment_memory_size,
	IN EFI_PHYSICAL_ADDRESS const dest_physical_address
)
{
	/** Program status. */
	EFI_STATUS status;
	/** Buffer to hold the segment data read from the file. */
	VOID* program_data = NULL;
	/** The amount of data to read into the buffer. */
	UINTN buffer_read_size = 0;
	/** The physical address at which to begin zero-filling. */
	EFI_PHYSICAL_ADDRESS zero_fill_start = 0;
	/** The number of bytes to zero fill. */
	UINTN zero_fill_count = 0;

	#ifdef DEBUG
		debug_print_line(L"Debug: Setting file pointer to segment "
			"offset '0x%llx'\n", segment_file_offset);
	#endif

	status = uefi_call_wrapper(kernel_img_file->SetPosition, 2,
		kernel_img_file, segment_file_offset);
	if(check_for_fatal_error(status, L"Error setting file pointer to segment offset")) {
		return status;
	}

	if(segment_file_size > 0) {
		buffer_read_size = segment_file_size;

		#ifdef DEBUG
			debug_print_line(L"Debug: Allocating segment buffer with size '0x%llx'\n",
				buffer_read_size);
		#endif

		status = uefi_call_wrapper(gBS->AllocatePool, 3,
			EfiLoaderCode, buffer_read_size, (VOID**)&program_data);
		if(check_for_fatal_error(status, L"Error allocating kernel segment buffer")) {
			return status;
		}

		#ifdef DEBUG
			debug_print_line(L"Debug: Reading segment data with file size '0x%llx'\n",
				buffer_read_size);
		#endif

		status = uefi_call_wrapper(kernel_img_file->Read, 3,
			kernel_img_file, &buffer_read_size, (VOID*)program_data);
		if(check_for_fatal_error(status, L"Error reading segment data")) {
			return status;
		}

		#ifdef DEBUG
			debug_print_line(L"Debug: Copying segment to address '0x%llx'\n",
				dest_physical_address);
		#endif

		status = uefi_call_wrapper(gBS->CopyMem, 3,
			dest_physical_address, program_data, segment_file_size);
		if(check_for_fatal_error(status, L"Error copying program section into memory")) {
			return status;
		}

		#ifdef DEBUG
			debug_print_line(L"Debug: Freeing program section data buffer\n");
		#endif

		status = uefi_call_wrapper(gBS->FreePool, 1, program_data);
		if(check_for_fatal_error(status, L"Error freeing program section")) {
			return status;
		}
	}

	// As per the ELF standard, if the size in memory is larger than the file
	// size the remainder is zero-filled (e.g. BSS).
	// Refer to ELF standard page 34.
	zero_fill_start = dest_physical_address + segment_file_size;
	zero_fill_count = segment_memory_size - segment_file_size;

	if(zero_fill_count > 0) {
		#ifdef DEBUG
			debug_print_line(L"Debug: Zero-filling %llu bytes at address '0x%llx'\n",
				zero_fill_count, zero_fill_start);
		#endif

		status = uefi_call_wrapper(gBS->SetMem, 3,
			zero_fill_start, zero_fill_count, 0);
		if(check_for_fatal_error(status, L"Error zero filling segment")) {
			return status;
		}
	}

	return EFI_SUCCESS;
}


/**
 * load_program_segments
 */
EFI_STATUS load_program_segments(
	IN EFI_FILE* const kernel_img_file,
	IN Elf64_Ehdr* const kernel_header_buffer,
	IN Elf64_Phdr* const kernel_program_headers_buffer,
	OUT EFI_PHYSICAL_ADDRESS* kernel_physical_base,
	OUT EFI_VIRTUAL_ADDRESS* kernel_virtual_base,
	OUT UINTN* kernel_image_size
)
{
	/** Program status. */
	EFI_STATUS status;
	/** The number of program headers. */
	const UINT16 n_program_headers = kernel_header_buffer->e_phnum;
	/** Program section iterator. */
	UINTN p = 0;
	/**
	 * Lowest p_vaddr across all PT_LOAD segments, page aligned.
	 * Used to compute each segment's offset within the physical allocation.
	 */
	EFI_VIRTUAL_ADDRESS min_vaddr = 0;
	/** Highest (p_vaddr + p_memsz) across all PT_LOAD segments. */
	EFI_VIRTUAL_ADDRESS max_vaddr_end = 0;
	/** Total memory span of all loadable segments. */
	UINTN image_size = 0;
	/** Number of pages to allocate. */
	UINTN page_count = 0;
	/** Allocated physical base address for the kernel image. */
	EFI_PHYSICAL_ADDRESS physical_base = 0;


	// Exit if there are no executable sections in the kernel image.
	if(n_program_headers == 0) {
		debug_print_line(
			L"Fatal Error: No program segments to load in Kernel image\n"
		);

		return EFI_INVALID_PARAMETER;
	}

	#ifdef DEBUG
		debug_print_line(L"Debug: Loading %u segments\n", n_program_headers);
	#endif

	// First pass: determine the full address range spanned by the PT_LOAD segments.
	// This is required to determine how much memory needs to be allocated for the
	// kernel image, and determine where it can be mapped into virtual memory.
	status = get_address_range_of_loadable_segments(
		kernel_program_headers_buffer,
		n_program_headers,
		&min_vaddr,
		&max_vaddr_end
	);
	if(EFI_ERROR(status)) {
		return status;
	}

	image_size = (UINTN)(max_vaddr_end - min_vaddr);
	page_count = EFI_SIZE_TO_PAGES(image_size);

	#ifdef DEBUG
		debug_print_line(
			L"Debug: Kernel image footprint:\n"
			L"  Virtual: 0x%llx - 0x%llx (0x%llx bytes, %lu pages)\n",
			min_vaddr,
			max_vaddr_end,
			(UINT64)image_size,
			(UINT64)page_count
		);
	#endif

	// Allocate a single contiguous physical block for the entire kernel image.
	// The segments' p_paddr fields are ignored: physical memory at a fixed
	// address may not be free, so the image is loaded wherever UEFI has room,
	// laid out by p_vaddr, and the page tables built in paging.c map it to the
	// virtual addresses it was linked at.
	status = uefi_call_wrapper(gBS->AllocatePages, 4,
		AllocateAnyPages, EfiLoaderData, page_count, &physical_base);
	if(check_for_fatal_error(status, L"Error allocating kernel image memory")) {
		return status;
	}

	#ifdef DEBUG
		debug_print_line(L"Debug: Allocated %lu pages at physical address '0x%llx'\n",
			(UINT64)page_count, physical_base);
	#endif

	/** Program headers pointer. */
	Elf64_Phdr* program_headers = kernel_program_headers_buffer;

	for(p = 0; p < n_program_headers; p++) {
		if(program_headers[p].p_type == PT_LOAD) {
			/** Physical destination within the allocation. */
			const EFI_PHYSICAL_ADDRESS dest_physical_addr =
				physical_base + (program_headers[p].p_vaddr - min_vaddr);

			status = load_segment(kernel_img_file,
				program_headers[p].p_offset,
				program_headers[p].p_filesz,
				program_headers[p].p_memsz,
				dest_physical_addr);
			if(EFI_ERROR(status)) {
				return status;
			}
		}
	}

	*kernel_physical_base = physical_base;
	*kernel_virtual_base  = min_vaddr;
	*kernel_image_size    = image_size;

	return EFI_SUCCESS;
}


/**
 * load_kernel_image
 */
EFI_STATUS load_kernel_image(
	IN EFI_FILE* const root_file_system,
	IN CHAR16* const kernel_image_filename,
	OUT EFI_VIRTUAL_ADDRESS* kernel_entry_point,
	OUT EFI_PHYSICAL_ADDRESS* kernel_physical_base,
	OUT EFI_VIRTUAL_ADDRESS* kernel_virtual_base,
	OUT UINTN* kernel_image_size
)
{
	/** Program status. */
	EFI_STATUS status;
	/** The kernel file handle. */
	EFI_FILE* kernel_img_file;
	/** The kernel ELF header buffer. */
	Elf64_Ehdr* kernel_header_buffer = NULL;
	/** The kernel program headers buffer. */
	Elf64_Phdr* kernel_program_headers_buffer = NULL;
	/** The ELF file identity buffer. */
	UINT8* elf_identity_buffer = NULL;

	#ifdef DEBUG
		debug_print_line(L"Debug: Reading kernel image file\n");
	#endif

	status = uefi_call_wrapper(root_file_system->Open, 5,
		root_file_system, &kernel_img_file, kernel_image_filename,
		EFI_FILE_MODE_READ, EFI_FILE_READ_ONLY);
	if(check_for_fatal_error(status, L"Error opening kernel file")) {
		return status;
	}

	// Read ELF Identity.
	// From here we can validate the compatibility of the kernel.
	status = read_elf_identity(kernel_img_file, &elf_identity_buffer);
	if(check_for_fatal_error(status, L"Error reading executable identity")) {
		return status;
	}

	// Validate the ELF file is valid.
	status = validate_elf_identity(elf_identity_buffer);
	if(EFI_ERROR(status)) {
		// Error message printed in validation function.
		return status;
	}

	// Validate the file is loadable.
	status = validate_kernel_image_is_loadable(elf_identity_buffer);
	if(EFI_ERROR(status)) {
		return status;
	}

	#ifdef DEBUG
		debug_print_line(L"Debug: ELF header is valid\n");
	#endif

	// Free identity buffer.
	status = uefi_call_wrapper(gBS->FreePool, 1, elf_identity_buffer);
	if(check_for_fatal_error(status, L"Error freeing kernel identity buffer")) {
		return status;
	}


	// Read the ELF file and program headers.
	status = read_elf_file(
		kernel_img_file,
		&kernel_header_buffer,
		&kernel_program_headers_buffer
	);
	if(check_for_fatal_error(status, L"Error reading ELF file")) {
		return status;
	}

	#ifdef DEBUG
		print_elf_file_info(kernel_header_buffer, kernel_program_headers_buffer);
	#endif

	// Set the kernel entry point to the address specified in the ELF header.
	*kernel_entry_point = kernel_header_buffer->e_entry;

	status = load_program_segments(
		kernel_img_file,
		kernel_header_buffer,
		kernel_program_headers_buffer,
		kernel_physical_base,
		kernel_virtual_base,
		kernel_image_size
	);
	if(EFI_ERROR(status)) {
		// In the case that loading the kernel segments failed, the error message will
		// have already been printed.
		return status;
	}

	// Cleanup.
	#ifdef DEBUG
		debug_print_line(L"Debug: Closing kernel binary\n");
	#endif

	status = uefi_call_wrapper(kernel_img_file->Close, 1, kernel_img_file);
	if(check_for_fatal_error(status, L"Error closing kernel image")) {
		return status;
	}

	#ifdef DEBUG
		debug_print_line(L"Debug: Freeing kernel header buffer\n");
	#endif

	status = uefi_call_wrapper(gBS->FreePool, 1, (VOID*)kernel_header_buffer);
	if(check_for_fatal_error(status, L"Error freeing kernel header buffer")) {
		return status;
	}

	#ifdef DEBUG
		debug_print_line(L"Debug: Freeing kernel program header buffer\n");
	#endif

	status = uefi_call_wrapper(gBS->FreePool, 1, (VOID*)kernel_program_headers_buffer);
	if(check_for_fatal_error(status, L"Error freeing kernel program headers buffer")) {
		return status;
	}


	return status;
}
