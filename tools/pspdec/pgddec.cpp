// Offline PGD (amctrl DRM) decryptor for game data files, e.g. Birth by Sleep's
// BBS1-3.DAT, which start with "\0PGD". The game hands the key to
// sceIoIoctl(fd, 0x04100001, key, 16) and expects decrypted reads; the host
// answers that ioctl by switching the fd to the file this tool writes.
//
// Links pspdecrypt's libkirk (GPL-3.0, references\pspdecrypt) at build time, like
// pspdec. It is a local-only tool: never shipped, never linked into a game exe.
// Game data stays on this machine.
//
// Usage: pgddec <in.DAT> <out-file> <key: 32 hex chars>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

extern "C"
{
#include "libkirk/kirk_engine.h"
#include "libkirk/amctrl.h"
}

namespace {
bool parse_key(const std::string &text, u8 key[16])
{
	if (text.size() != 32) return false;
	for (int i = 0; i < 16; ++i)
	{
		unsigned value = 0;
		if (std::sscanf(text.c_str() + i * 2, "%2x", &value) != 1) return false;
		key[i] = static_cast<u8>(value);
	}
	return true;
}
}

int main(int argc, char **argv)
{
	if (argc != 4)
	{
		std::fprintf(stderr, "usage: %s <in.DAT> <out-file> <key: 32 hex chars>\n", argv[0]);
		return 2;
	}
	u8 key[16];
	if (!parse_key(argv[3], key))
	{
		std::fprintf(stderr, "[!] key must be 32 hex characters\n");
		return 2;
	}
	std::ifstream in(argv[1], std::ios::binary);
	if (!in)
	{
		std::fprintf(stderr, "[!] cannot open %s\n", argv[1]);
		return 1;
	}
	u8 header[0x90];
	if (!in.read(reinterpret_cast<char *>(header), sizeof header) ||
	    std::memcmp(header, "\0PGD", 4) != 0)
	{
		std::fprintf(stderr, "[!] %s is not a PGD file (no \\0PGD magic)\n", argv[1]);
		return 1;
	}

	kirk_init();
	// The flag picks the fixed DNAS key that pgd_open checks both header MACs
	// with: 2 is the usual one for game data opened through sceIoIoctl
	// 0x04100001, 1 the other. Each try gets a fresh copy of the header, since
	// pgd_open decrypts part of it in place once the checks pass.
	PGD_DESC *pgd = nullptr;
	u8 work[sizeof header];
	for (int flag : {2, 1})
	{
		std::memcpy(work, header, sizeof header);
		pgd = pgd_open(work, flag, key);
		if (pgd != nullptr)
		{
			std::fprintf(stderr, "[i] header MACs OK with flag %d\n", flag);
			break;
		}
	}
	if (pgd == nullptr)
	{
		std::fprintf(stderr, "[!] pgd_open failed with flags 2 and 1: header MAC check failed (wrong key?)\n");
		return 1;
	}
	std::fprintf(stderr, "[i] data_size=%u block_size=%u data_offset=0x%X blocks=%u\n",
	             pgd->data_size, pgd->block_size, pgd->data_offset, pgd->block_nr);

	std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
	if (!out)
	{
		std::fprintf(stderr, "[!] cannot write %s\n", argv[2]);
		pgd_close(pgd);
		return 1;
	}
	std::uint64_t written = 0;
	for (u32 block = 0; block < pgd->block_nr; ++block)
	{
		std::memset(pgd->block_buf, 0, pgd->block_size);
		in.clear();
		in.seekg(static_cast<std::streamoff>(pgd->data_offset) + static_cast<std::streamoff>(block) * pgd->block_size);
		in.read(reinterpret_cast<char *>(pgd->block_buf), pgd->block_size);
		pgd_decrypt_block(pgd, static_cast<int>(block));
		const std::uint64_t left = pgd->data_size - written;
		const std::uint64_t take = left < pgd->block_size ? left : pgd->block_size;
		out.write(reinterpret_cast<const char *>(pgd->block_buf), static_cast<std::streamsize>(take));
		if (block == 0)
		{
			std::fprintf(stderr, "[i] first plaintext bytes:");
			for (int i = 0; i < 16; ++i) std::fprintf(stderr, " %02x", pgd->block_buf[i]);
			std::fprintf(stderr, "\n");
		}
		written += take;
	}
	pgd_close(pgd);
	if (!out)
	{
		std::fprintf(stderr, "[!] write failed\n");
		return 1;
	}
	std::fprintf(stderr, "[+] wrote %s (%llu bytes)\n", argv[2], static_cast<unsigned long long>(written));
	return 0;
}
