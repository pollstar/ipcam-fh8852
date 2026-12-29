/*
 * isptrace.c — a trace of WRITES to the ISP registers, not a snapshot of state.
 *
 * Why. State comparison is exhausted: 3216 ISP registers and 2304 sensor registers
 * match between stock and us (the whole colour part byte for byte), yet the
 * result differs — in stock the CMEAN chroma statistics are alive, with us
 * exactly 128. So the matter is not in the values but in the ORDER and TIMING of the writes,
 * or in a step we don't have at all. A snapshot won't show that.
 *
 * How. Stock writes registers with ordinary writes into mmap(/dev/mem), without a
 * system call per write, so they can't be intercepted via
 * LD_PRELOAD: there is nothing to trap. But the same physical region can be
 * mapped by a second process and polled often, recording every
 * change. This reconstructs the sequence: what follows what and how
 * many milliseconds from the start.
 *
 * What the method honestly does NOT see:
 *   - writes of the same value (the register did not change — no change);
 *   - two writes to one register between adjacent polls (only the
 *     last is visible);
 *   - the exact moment: the resolution equals the polling period.
 * So the trace is good for answering "in what order is it configured" and
 * "what is written that we don't have", but not for counting the number of
 * writes.
 *
 * Read only: writes nothing to registers, safe on top of stock.
 *
 *   isptrace <seconds> [file] [period_us] [--all-regs]
 *
 * By default two free-running hardware counters are skipped
 * (0x0114 and 0x1420): they change on every poll and drown the trace.
 * --all-regs brings them back.
 *
 * ATTENTION: a polling period below ~500 us hangs the camera hard (polling
 * competes for the bus with the ISP pipeline). The default is 2000 us.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>

/* Free-running hardware counters: they change on EVERY poll and drown
 * the trace (14954 changes in 20 s idle, and all of them these two). They have
 * nothing to do with configuration, so they are skipped by default;
 * the --all-regs switch brings them back into the trace. */
static int skip_reg(unsigned off)
{
	return off == 0x0114 || off == 0x1420;
}

#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u
/* We trace the whole region: what we lack is of interest too. */
#define TRACE_LIMIT  ISP_REG_SIZE

/* Milliseconds from the start of the trace: monotonic clock, the RTC on this board
 * does not work (always 1970), so CLOCK_REALTIME won't do. */
static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
	const unsigned nreg = TRACE_LIMIT / 4;
	volatile uint32_t *regs;
	uint32_t *prev;
	FILE *out = stdout;
	long long t0, deadline;
	unsigned long polls = 0, events = 0;
	int secs = 10, fd;
	unsigned poll_us = 2000;
	int all_regs = 0;

	if (argc > 1)
		secs = atoi(argv[1]);
	if (secs <= 0)
		secs = 10;
	/* The third argument is the polling period in microseconds. Less than 500 we don't
	 * allow: below that the very same failure begins. */
	if (argc > 3) {
		const long v = atol(argv[3]);

		poll_us = v < 500 ? 500 : (unsigned)v;
	}

	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "--all-regs"))
			all_regs = 1;

	if (argc > 2 && strcmp(argv[2], "--all-regs")) {
		out = fopen(argv[2], "w");
		if (!out) {
			fprintf(stderr, "isptrace: %s: %s\n", argv[2],
				strerror(errno));
			return 1;
		}
	}

	prev = calloc(nreg, sizeof *prev);
	if (!prev) {
		fprintf(stderr, "isptrace: out of memory\n");
		return 1;
	}

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "isptrace: /dev/mem: %s\n", strerror(errno));
		return 1;
	}

	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd,
		    ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "isptrace: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	/* Initial state: everything already in the registers is treated as background
	 * and not written to the trace — otherwise the first pass would give 3216 "events". */
	for (unsigned i = 0; i < nreg; i++)
		prev[i] = regs[i];

	t0 = now_ms();
	deadline = t0 + (long long)secs * 1000;

	fprintf(out, "# ISP write trace, %d s, range 0x%x, step 4, polling every %u us\n",
		secs, TRACE_LIMIT, poll_us);
	fprintf(out, "# ms  register  old -> new\n");

	while (now_ms() < deadline) {
		/* The pause is mandatory. Without it tight polling competes for the bus
		 * with the live ISP pipeline and hangs the camera hard: SSH is silent,
		 * ping comes back distorted, only a power cycle helps
		 * (checked on stock, ~70 s to failure). A resolution of
		 * a few milliseconds is enough for the question of the ORDER of writes:
		 * the stock configuration takes seconds. */
		usleep(poll_us);
		polls++;
		for (unsigned i = 0; i < nreg; i++) {
			const uint32_t v = regs[i];

			if (v == prev[i])
				continue;
			if (!all_regs && skip_reg(i * 4)) {
				prev[i] = v;   /* tracked but not printed */
				continue;
			}
			fprintf(out, "%6lld  %04x  %08x -> %08x\n",
				now_ms() - t0, i * 4, prev[i], v);
			prev[i] = v;
			events++;
		}
	}

	fprintf(out, "# polls: %lu, changes: %lu\n", polls, events);
	if (out != stdout)
		fclose(out);
	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	free(prev);
	return 0;
}
