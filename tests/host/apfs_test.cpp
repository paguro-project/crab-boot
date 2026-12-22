// SPDX-License-Identifier: GPL-2.0
/*
 * Host test for src/storage/apfs.cpp and gpt.cpp: lists the APFS volume
 * groups of a GPT disk (an image or a raw disk device made by
 * hdiutil/diskutil) and prints the NVRAM boot-volume value each would
 * have (macos.cpp: GUIDs printed from their on-disk bytes).
 *
 *   c++ -std=c++23 -iquote src/core -iquote src/storage \
 *       tests/host/apfs_test.cpp src/storage/apfs.cpp src/storage/gpt.cpp \
 *       src/core/crc32.cpp -o build/apfs_test
 *   build/apfs_test /dev/rdiskN
 */
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/disk.h>
#include <sys/ioctl.h>
#endif

#include "apfs.h"
#include "gpt.h"

namespace {

constexpr u32 blockSize = 512;

bool fileRead(void *ctx, u64 lba, u32 count, u8 *buf)
{
	int fd = *static_cast<int *>(ctx);
	ssize_t n = (ssize_t)count * blockSize;
	return pread(fd, buf, (size_t)n, (off_t)(lba * blockSize)) == n;
}

void guidText(char *out, const u8 *g)
{
	u32 o = 0;
	for (u32 i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10)
			out[o++] = '-';
		o += (u32)snprintf(out + o, 3, "%02X", g[i]);
	}
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: apfs_test <disk or image>\n");
		return 2;
	}
	int fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		perror(argv[1]);
		return 2;
	}
	off_t size = lseek(fd, 0, SEEK_END);
#ifdef __APPLE__
	u64 blocks = 0; /* a raw disk device has no file size */
	if (size <= 0 && !ioctl(fd, DKIOCGETBLOCKCOUNT, &blocks))
		size = (off_t)(blocks * blockSize);
#endif
	static struct gptTable t;
	GptStatus st = gptRead(fileRead, &fd, blockSize,
			       (u64)size / blockSize, t);
	printf("gpt: %s, %u partitions\n", gptStatusName(st), t.count);
	if (st != GptStatus::ok)
		return 1;
	int groupsWithSystem = 0;
	for (u32 k = 0; k < t.count; k++) {
		const struct gptPart &p = t.parts[k];
		char part[40];
		guidText(part, p.guid);
		printf("part %u: %s, guid bytes %s\n", p.index,
		       gptTypeName(p.type), part);
		if (p.type != GptType::apfs)
			continue;
		struct apfsSource src = { fileRead, &fd, blockSize, p.firstLba,
					  p.lastLba - p.firstLba + 1 };
		static struct apfsGroup g[apfsMaxGroups];
		u32 n = 0;
		ApfsStatus as = apfsScan(src, g, apfsMaxGroups, &n);
		printf("  apfs: %s, %u groups\n", apfsStatusName(as), n);
		for (u32 i = 0; i < n; i++) {
			char vg[40];
			guidText(vg, g[i].uuid);
			printf("  \"%s\" system=%d volumes=%u\n"
			       "  EF57347C-0000-AA11-AA11-00306543ECAC:%s:%s\n",
			       g[i].name, g[i].hasSystem, g[i].volumes, part, vg);
			groupsWithSystem += g[i].hasSystem;
		}
	}
	close(fd);
	return groupsWithSystem ? 0 : 1;
}
