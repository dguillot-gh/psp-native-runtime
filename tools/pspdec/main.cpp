// Minimal PSP EBOOT decryptor built around pspdecrypt's PrxDecrypter + libkirk.
// Usage: pspdec <encrypted-EBOOT.BIN> [output-file]
// Game code stays on this machine; this tool is only for local analysis.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "PrxDecrypter.h"

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		fprintf(stderr, "usage: %s <encrypted-EBOOT.BIN> [output-file]\n", argv[0]);
		return 2;
	}

	std::string inPath = argv[1];
	std::string outPath = (argc > 2) ? argv[2] : inPath + ".dec";

	std::ifstream in(inPath, std::ios::binary | std::ios::ate);
	if (!in)
	{
		fprintf(stderr, "cannot open %s\n", inPath.c_str());
		return 1;
	}
	std::streamsize sz = in.tellg();
	if (sz < 0x150)
	{
		fprintf(stderr, "input too small (%lld)\n", (long long)sz);
		return 1;
	}
	in.seekg(0);
	std::vector<u8> buf((size_t)sz);
	if (!in.read((char*)buf.data(), sz))
	{
		fprintf(stderr, "read failed\n");
		return 1;
	}
	in.close();

	u32 magic = *(u32*)buf.data();
	u32 tag = *(u32*)((u8*)buf.data() + 0xD0);
	unsigned long long compSize = *(u32*)((u8*)buf.data() + 0xB0);
	fprintf(stderr, "[i] input : %s (%llu bytes)\n", inPath.c_str(), (unsigned long long)sz);
	fprintf(stderr, "[i] magic : %08X (PSP_MAGIC 0x5053507E)", magic, magic == 0x5053507E ? " ok" : " MISMATCH");
	fprintf(stderr, "\n[i] tag   : %08X   comp_size@0xB0: %08X (%llu)\n",
	        tag, compSize, compSize);

	if (magic != 0x5053507E)
	{
		fprintf(stderr, "[!] warning: not a standard PSP magic; attempting PRX decrypt anyway\n");
	}

	// in-place decrypt (pspDecryptType2 supports outbuf == inbuf)
	int r = pspDecryptPRX(buf.data(), buf.data(), (u32)sz, nullptr, true);
	if (r < 0)
	{
		fprintf(stderr, "[!] pspDecryptPRX failed: %d\n", r);
		return 1;
	}
	fprintf(stderr, "[i] decrypted %d bytes\n", r);

	std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
	out.write((const char*)buf.data(), r);
	if (!out)
	{
		fprintf(stderr, "[!] write to %s failed\n", outPath.c_str());
		return 1;
	}
	out.close();

	fprintf(stderr, "[+] wrote %s (%d bytes)\n", outPath.c_str(), r);

	// quick sanity: where is the ELF?
	std::string elfAt = "not found";
	for (unsigned off = 0; off + 4 <= (unsigned)r; off += 0x10)
	{
		if (buf[off] == 0x7F && buf[off+1] == 'E' && buf[off+2] == 'L' && buf[off+3] == 'F')
		{
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "0x%X", off);
			elfAt = tmp;
			break;
		}
	}
	fprintf(stderr, "[i] ELF magic at: %s\n", elfAt.c_str());
	return 0;
}
