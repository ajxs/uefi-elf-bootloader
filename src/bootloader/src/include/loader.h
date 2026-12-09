/**
 * @file loader.h
 * @author ajxs
 * @date Aug 2019
 * @brief Functionality for loading the Kernel executable.
 * Contains functionality for loading the Kernel ELF executable.
 */

#ifndef BOOTLOADER_LOADER_H
#define BOOTLOADER_LOADER_H 1

#include <efi.h>
#include <efilib.h>

/**
 * @brief Loads an ELF segment.
 * Reads the ELF segment from the kernel binary, then copies the segment data
 * to its required physical memory address.
 * @param[in] kernel_img_file The Kernel EFI file entity to read from.
 * @param[in] segment_file_offset The segment's offset into the ELF binary.
 * @param[in] segment_file_size The segment's size in the ELF binary.
 * @param[in] segment_memory_size The size of the segment loaded into memory.
 * @param[in] dest_physical_address The physical memory address to load the segment to.
 * @return The program status.
 * @retval EFI_SUCCESS    If the function executed successfully.
 * @retval other          Any other value is an EFI error code.
 */
EFI_STATUS load_segment(
	IN EFI_FILE* const kernel_img_file,
	IN EFI_PHYSICAL_ADDRESS const segment_file_offset,
	IN UINTN const segment_file_size,
	IN UINTN const segment_memory_size,
	IN EFI_PHYSICAL_ADDRESS const dest_physical_address
);

/**
 * @brief Loads the ELF program segments.
 * Allocates one block of physical memory at any free address and loads the
 * Kernel ELF binary's program segments into it, laid out by virtual address.
 * @param[in] kernel_img_file The Kernel EFI file entity to read from.
 * @param[in] kernel_header_buffer The Kernel header buffer.
 * @param[in] kernel_program_headers_buffer The kernel program headers buffer.
 * @param[out] kernel_physical_base Physical address of the kernel allocation.
 * @param[out] kernel_virtual_base Virtual address that maps to
 *   kernel_physical_base (lowest p_vaddr, rounded down to a page).
 * @param[out] kernel_image_size Size of the kernel image in memory.
 * @return The program status.
 * @retval EFI_SUCCESS    If the function executed successfully.
 * @retval other          Any other value is an EFI error code.
 */
EFI_STATUS load_program_segments(
	IN EFI_FILE* const kernel_img_file,
	IN Elf64_Ehdr* const kernel_header_buffer,
	IN Elf64_Phdr* const kernel_program_headers_buffer,
	OUT EFI_PHYSICAL_ADDRESS* kernel_physical_base,
	OUT EFI_VIRTUAL_ADDRESS* kernel_virtual_base,
	OUT UINTN* kernel_image_size
);

#endif
