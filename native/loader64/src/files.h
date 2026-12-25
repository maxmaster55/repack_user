// The files a program can see: its archive, scratch files and one output file.
// Nothing else on this machine is visible to it.
#pragma once

#include "objects.h"

#define ARCHIVE_NAME "packed.rz"

// Show the archive in the program's current folder. `fd` is only for FILE_SEEKABLE;
// a FILE_SEQUENTIAL archive is read from the packed data stream.
void files_set_archive(FileKind kind, int fd, u64 size);

// Bytes of a FILE_SEQUENTIAL archive the program has not read.
u64 files_archive_left(void);

// A nameless scratch file in the current directory.
int files_open_scratch(void);

extern const Export files_exports[];
