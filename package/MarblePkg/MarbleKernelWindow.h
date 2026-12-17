// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef MARBLE_KERNEL_WINDOW_H
#define MARBLE_KERNEL_WINDOW_H

/* The XNU managed window is one flat 16 GiB span. Only the head allocation
 * behind the loaded image has to be contiguous; DarwinBoot retires the holes
 * and firmware reservations through /chosen/darwinboot-memory-excluded. */
#define MARBLE_KERNEL_WINDOW_BYTES 0x400000000ULL
#define MARBLE_KERNEL_HEAD_BYTES   0x24000000ULL
#define MARBLE_KERNEL_BLOCK_SIZE   0x200000ULL

STATIC
BOOLEAN
MarbleDescriptorRange (CONST EFI_MEMORY_DESCRIPTOR *Descriptor, UINT64 *Start, UINT64 *End)
{
  if ((Descriptor->Type != EfiConventionalMemory) || (Descriptor->NumberOfPages == 0) ||
      (Descriptor->NumberOfPages > (MAX_UINT64 - Descriptor->PhysicalStart) / EFI_PAGE_SIZE)) {
    return FALSE;
  }
  *Start = Descriptor->PhysicalStart;
  *End = Descriptor->PhysicalStart + Descriptor->NumberOfPages * EFI_PAGE_SIZE;
  return TRUE;
}

STATIC
UINT64
MarbleRunEnd (CONST VOID *Map, UINTN Size, UINTN Stride, UINT64 Address, UINT64 Limit)
{
  UINTN Offset;
  UINT64 Start, End;
  BOOLEAN Extended;
  do {
    Extended = FALSE;
    for (Offset = 0; (Offset + Stride <= Size) && (Address < Limit); Offset += Stride) {
      if (MarbleDescriptorRange ((CONST EFI_MEMORY_DESCRIPTOR *)((CONST UINT8 *)Map + Offset), &Start, &End) &&
          (Start <= Address) && (Address < End)) {
        Address = End;
        Extended = TRUE;
      }
    }
  } while (Extended && (Address < Limit));
  return (Address < Limit) ? Address : Limit;
}

STATIC
UINT64
MarbleUsableNext (CONST VOID *Map, UINTN Size, UINTN Stride, UINT64 Address, UINT64 Limit)
{
  UINTN Offset;
  UINT64 Start, End;
  for (Offset = 0; Offset + Stride <= Size; Offset += Stride) {
    if (MarbleDescriptorRange ((CONST EFI_MEMORY_DESCRIPTOR *)((CONST UINT8 *)Map + Offset), &Start, &End) &&
        (End > Address) && (Start < Limit)) {
      Limit = (Start > Address) ? Start : Address;
    }
  }
  return Limit;
}

STATIC
UINT64
MarbleWindowUsable (CONST VOID *Map, UINTN MapSize, UINTN Stride, UINT64 Base, UINT64 Size)
{
  UINT64 Limit = Base + Size, Cursor, End, Usable = 0;
  for (Cursor = Base; Cursor < Limit; Cursor = End) {
    Cursor = MarbleUsableNext (Map, MapSize, Stride, Cursor, Limit);
    End = MarbleRunEnd (Map, MapSize, Stride, Cursor, Limit);
    Usable += End - Cursor;
  }
  return Usable;
}

STATIC
UINT64
MarbleWindowStart (CONST VOID *Map, UINTN MapSize, UINTN Stride, UINT64 Block,
                   UINT64 Head, UINT64 Size, UINT64 SkipUsable, UINT64 SkipAddress, UINT64 *Usable)
{
  UINTN Index;
  UINT64 Start, End, Candidate, Bytes, Best = 0;
  *Usable = 0;
  if ((Head == 0) || (Head > Size)) { return 0; }
  for (Index = 0; Index + Stride <= MapSize; Index += Stride) {
    if (!MarbleDescriptorRange ((CONST EFI_MEMORY_DESCRIPTOR *)((CONST UINT8 *)Map + Index), &Start, &End) ||
        (Start > MAX_UINT64 - 2 * Block)) { continue; }
    Candidate = (Start + Block - 1) & ~(Block - 1);
    if ((Candidate >= End) || (Candidate > MAX_UINT64 - Size) ||
        (MarbleRunEnd (Map, MapSize, Stride, Candidate, Candidate + Head) != Candidate + Head)) { continue; }
    Bytes = MarbleWindowUsable (Map, MapSize, Stride, Candidate, Size);
    if ((Bytes > SkipUsable) || ((Bytes == SkipUsable) && (Candidate <= SkipAddress))) { continue; }
    if ((Best == 0) || (Bytes > *Usable) || ((Bytes == *Usable) && (Candidate < Best))) {
      Best = Candidate;
      *Usable = Bytes;
    }
  }
  return Best;
}

/* Allocate a contiguous loader-owned head at the start of the best 16 GiB
 * window. The returned base is the window base; the kernel's load offset
 * within a 2 MiB block is added by DarwinBoot. */
STATIC
BOOLEAN
MarbleKernelWindowAllocate (UINT64 WindowSize, UINT64 HeadSize, EFI_PHYSICAL_ADDRESS *Base)
{
  EFI_MEMORY_DESCRIPTOR *Map = NULL;
  UINTN Capacity = 0, MapSize = 0, Key = 0, Stride = 0;
  UINT32 Version = 0;
  UINT64 HeadAlloc = HeadSize + MARBLE_KERNEL_BLOCK_SIZE;
  UINT64 SkipUsable = MAX_UINT64, SkipAddress = 0;
  EFI_STATUS Status = EFI_OUT_OF_RESOURCES;
  *Base = 0;
  if ((HeadSize == 0) || (HeadSize > WindowSize)) { return FALSE; }
  for (UINTN Attempt = 0; Attempt < 8; Attempt++) {
    if (Map == NULL) {
      MapSize = 0;
      Status = gBS->GetMemoryMap (&MapSize, Map, &Key, &Stride, &Version);
      if (Status != EFI_BUFFER_TOO_SMALL) { break; }
      Capacity = MapSize / sizeof (EFI_MEMORY_DESCRIPTOR) + 16;
      Map = AllocatePool (Capacity * sizeof (EFI_MEMORY_DESCRIPTOR));
      if (Map == NULL) { return FALSE; }
      MapSize = Capacity * sizeof (EFI_MEMORY_DESCRIPTOR);
    }
    Status = gBS->GetMemoryMap (&MapSize, Map, &Key, &Stride, &Version);
    if (Status == EFI_BUFFER_TOO_SMALL) {
      FreePool (Map); Map = NULL; Capacity = 0;
      continue;
    }
    if (EFI_ERROR (Status)) { break; }
    for (;;) {
      UINT64 Usable = 0;
      UINT64 Candidate = MarbleWindowStart (Map, MapSize, Stride, MARBLE_KERNEL_BLOCK_SIZE,
                                            HeadAlloc, WindowSize, SkipUsable, SkipAddress, &Usable);
      EFI_PHYSICAL_ADDRESS Address;
      if (Candidate == 0) { Status = EFI_OUT_OF_RESOURCES; break; }
      Address = Candidate;
      Status = gBS->AllocatePages (AllocateAddress, EfiLoaderCode, EFI_SIZE_TO_PAGES (HeadAlloc), &Address);
      if (!EFI_ERROR (Status)) {
        *Base = Candidate;
        FreePool (Map);
        return TRUE;
      }
      SkipUsable = Usable;
      SkipAddress = Candidate;
    }
    break;
  }
  if (Map != NULL) { FreePool (Map); }
  return FALSE;
}

#endif
