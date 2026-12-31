/* Segment sizes in a stream frame header that wrap a 32-bit or a
 * size_t sum. CLIENT_SOURCE is one of the interop RPC clients; its
 * read_frame is called on a socketpair, and every frame below must
 * be refused. A uint32_t sum of 0x80000000 and 0x80000001 is 1,
 * which made a 24-byte frame look complete. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef CLIENT_SOURCE
#error CLIENT_SOURCE
#endif

#define main frame_read_client_main
#include CLIENT_SOURCE
#undef main

static void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t) v;
	p[1] = (uint8_t) (v >> 8);
	p[2] = (uint8_t) (v >> 16);
	p[3] = (uint8_t) (v >> 24);
}

/* Write the bytes, close the write side, and read one frame. */
static ssize_t feed(const uint8_t *bytes, size_t len, uint8_t *buf, size_t cap)
{
	int sv[2];
	ssize_t r;

	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
		perror("socketpair");
		return -2;
	}
	if (write(sv[0], bytes, len) != (ssize_t) len) {
		perror("write");
		close(sv[0]);
		close(sv[1]);
		return -2;
	}
	shutdown(sv[0], SHUT_WR);
	r = read_frame(sv[1], buf, cap);
	close(sv[0]);
	close(sv[1]);
	return r;
}

static int refused(const char *name, const uint8_t *bytes, size_t len)
{
	static uint8_t buf[16384];
	ssize_t r = feed(bytes, len, buf, sizeof buf);

	if (r != -1) {
		fprintf(stderr, "%s: %s read %ld bytes, want -1\n",
			CLIENT_SOURCE, name, (long) r);
		return 1;
	}
	return 0;
}

int main(void)
{
	uint8_t frame[32];
	uint8_t buf[64];
	ssize_t r;
	int bad = 0;

	/* 2 segments of 0x80000000 words: a uint32_t sum is 0. */
	memset(frame, 0, sizeof frame);
	put_le32(frame, 1);
	put_le32(frame + 4, 0x80000000u);
	put_le32(frame + 8, 0x80000000u);
	bad |= refused("2 x 0x80000000", frame, 16);

	/* 0x80000000 + 0x80000001 words: a uint32_t sum is 1, and the
	 * 8 bytes after the table complete that frame. */
	put_le32(frame + 8, 0x80000001u);
	bad |= refused("0x80000000 + 0x80000001", frame, 24);

	/* 3 segments of 0xffffffff, 0xffffffff and 2 words: a 32-bit
	 * size_t sum is 0. */
	memset(frame, 0, sizeof frame);
	put_le32(frame, 2);
	put_le32(frame + 4, 0xffffffffu);
	put_le32(frame + 8, 0xffffffffu);
	put_le32(frame + 12, 2);
	bad |= refused("0xffffffff + 0xffffffff + 2", frame, 16);

	/* 1 segment of 0x20000000 words: a 32-bit size_t byte count is 0. */
	memset(frame, 0, sizeof frame);
	put_le32(frame + 4, 0x20000000u);
	bad |= refused("1 x 0x20000000", frame, 8);

	/* 1 segment of 1 word is read whole. */
	memset(frame, 0, sizeof frame);
	put_le32(frame + 4, 1);
	memset(frame + 8, 0x5a, 8);
	r = feed(frame, 16, buf, sizeof buf);
	if (r != 16 || memcmp(buf, frame, 16) != 0) {
		fprintf(stderr, "%s: 1-word frame read %ld bytes, want 16\n",
			CLIENT_SOURCE, (long) r);
		bad = 1;
	}
	return bad;
}
