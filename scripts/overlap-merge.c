/* Build the overlap expected table from the two oracle files.
 * Link this program with the lease library.
 * A release clear keeps those bytes and returns 0.
 * A debug throw keeps the input bytes and returns -1.
 * Every other row keeps the lease bytes and the lease return.
 */
#define _GNU_SOURCE
#include "capnp_c.h"
#include "overlap-layouts.h"
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

struct ov_cls {
	int32_t kind;
	uint64_t w[8];
};

struct ov_exp {
	int32_t rc;
	uint8_t sig;
	uint8_t can;
	uint8_t pad[2];
	uint64_t w[8];
};

static sigjmp_buf jb;
static void onsegv(int s)
{
	(void) s;
	siglongjmp(jb, 1);
}

static void put64(char *p, uint64_t v)
{
	memcpy(p, &v, 8);
}
static uint64_t get64(const char *p)
{
	uint64_t v;
	memcpy(&v, p, 8);
	return v;
}

struct base_job {
	const uint64_t *in;
	char b[96];
	int rc;
	int sig;
};

static void *base_thr(void *arg)
{
	struct base_job *job = arg;
	struct capn c;
	struct capn_segment seg;
	capn_ptr root, nil;
	stack_t ss;
	struct sigaction sa;
	char *alt;

	alt = malloc(SIGSTKSZ);
	memset(&ss, 0, sizeof ss);
	ss.ss_sp = alt;
	ss.ss_size = SIGSTKSZ;
	sigaltstack(&ss, NULL);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = onsegv;
	sa.sa_flags = SA_ONSTACK | SA_NODEFER;
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	if (sigsetjmp(jb, 1)) {
		job->rc = -1000;
		job->sig = 11;
		return NULL;
	}
	memset(&c, 0, sizeof c);
	memset(&seg, 0, sizeof seg);
	seg.data = job->b;
	seg.cap = 96;
	seg.len = 64;
	seg.capn = &c;
	c.seglist = &seg;
	c.segnum = 1;
	memset(&root, 0, sizeof root);
	root.type = CAPN_STRUCT;
	root.seg = &seg;
	root.data = job->b;
	root.ptrs = 1;
	memset(&nil, 0, sizeof nil);
	job->rc = capn_setp(root, 0, nil);
	job->sig = 0;
	return NULL;
}

static void base_run(const uint64_t *in, struct ov_exp *exp)
{
	struct base_job job;
	pthread_t th;
	pthread_attr_t attr;
	int i;

	memset(&job, 0, sizeof job);
	job.in = in;
	memset(job.b, 0x5a, sizeof job.b);
	for (i = 0; i < 8; i++)
		put64(job.b + i * 8, in[i]);
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 256 * 1024);
	if (pthread_create(&th, &attr, base_thr, &job))
		exit(2);
	pthread_attr_destroy(&attr);
	pthread_join(th, NULL);
	memset(exp, 0, sizeof *exp);
	exp->rc = job.rc;
	exp->sig = (uint8_t) job.sig;
	exp->can = (uint8_t) job.b[64];
	for (i = 0; i < 8; i++)
		exp->w[i] = get64(job.b + i * 8);
}

struct walk {
	FILE *rel;
	FILE *dbg;
	FILE *out;
	int n;
	int crashes;
};

static void on_layout(const uint64_t *w, void *ud)
{
	struct walk *g = ud;
	struct ov_cls rel, dbg;
	struct ov_exp exp;
	int i;

	if (fread(&rel, sizeof rel, 1, g->rel) != 1 ||
	    fread(&dbg, sizeof dbg, 1, g->dbg) != 1) {
		fprintf(stderr, "short read at %d\n", g->n);
		exit(2);
	}
	memset(&exp, 0, sizeof exp);
	if (rel.kind == 0) {
		exp.rc = 0;
		exp.can = 0x5a;
		memcpy(exp.w, rel.w, sizeof exp.w);
	} else if (dbg.kind == 1) {
		exp.rc = -1;
		exp.can = 0x5a;
		for (i = 0; i < 8; i++)
			exp.w[i] = w[i];
	} else {
		base_run(w, &exp);
		g->crashes++;
	}
	if (fwrite(&exp, sizeof exp, 1, g->out) != 1)
		exit(2);
	g->n++;
	if ((g->n % 1000) == 0) {
		fprintf(stderr, "merged %d crashes %d\n", g->n, g->crashes);
		fflush(g->out);
	}
}

int main(int argc, char **argv)
{
	struct walk g;
	long rsz, dsz;

	if (argc != 4)
		return 2;
	g.rel = fopen(argv[1], "rb");
	g.dbg = fopen(argv[2], "rb");
	g.out = fopen(argv[3], "wb");
	g.n = 0;
	g.crashes = 0;
	if (!g.rel || !g.dbg || !g.out)
		return 2;
	fseek(g.rel, 0, SEEK_END);
	fseek(g.dbg, 0, SEEK_END);
	rsz = ftell(g.rel);
	dsz = ftell(g.dbg);
	rewind(g.rel);
	rewind(g.dbg);
	fprintf(stderr, "sizeof cls %zu exp %zu rel %ld dbg %ld\n",
		sizeof(struct ov_cls), sizeof(struct ov_exp), rsz, dsz);
	if (rsz != 23010 * (long) sizeof(struct ov_cls) ||
	    dsz != 23010 * (long) sizeof(struct ov_cls)) {
		fprintf(stderr, "size mismatch\n");
		return 2;
	}
	ov_each_layout(on_layout, &g);
	fprintf(stderr, "layouts %d crashes %d\n", g.n, g.crashes);
	fclose(g.out);
	return g.n == 23010 ? 0 : 2;
}
