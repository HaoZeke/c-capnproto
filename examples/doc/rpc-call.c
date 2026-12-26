#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "capn-rpc.h"
#include "capnp_c.h"

#define QMAX 8

struct frame {
	uint8_t *p;
	size_t n;
};

struct queue {
	struct frame f[QMAX];
	int n;
};

static int fail(const char *msg)
{
	fprintf(stderr, "rpc-call: %s\n", msg);
	return 1;
}

static int send_frame(void *ctx, const uint8_t *d, size_t n)
{
	struct queue *q = ctx;
	uint8_t *p;

	if (q->n >= QMAX)
		return -1;
	p = malloc(n ? n : 1);
	if (p == NULL)
		return -1;
	memcpy(p, d, n);
	q->f[q->n].p = p;
	q->f[q->n].n = n;
	q->n++;
	return 0;
}

static int pump(struct capn_rpc_conn *c, struct queue *q)
{
	int i, n;

	n = q->n;
	for (i = 0; i < n; i++) {
		if (capn_rpc_handle(c, q->f[i].p, q->f[i].n) != 0)
			return -1;
	}
	for (i = 0; i < n; i++)
		free(q->f[i].p);
	if (q->n > n) {
		memmove(q->f, q->f + n,
			(size_t)(q->n - n) * sizeof q->f[0]);
		q->n -= n;
	} else {
		q->n = 0;
	}
	return 0;
}

static int settle(struct capn_rpc_conn *vat, struct capn_rpc_conn *client,
		  struct queue *to_vat, struct queue *to_client)
{
	if (pump(vat, to_vat) != 0 || pump(client, to_client) != 0)
		return -1;
	return 0;
}

static int calls;

static int doubler(void *server, uint64_t interface_id, uint16_t method_id,
		   capn_ptr params, capn_ptr results)
{
	uint32_t in;

	(void)server;
	(void)interface_id;
	(void)method_id;
	calls++;
	capn_resolve(&params);
	if (params.type != CAPN_STRUCT)
		in = 0;
	else if (params.seg == NULL || params.seg->capn == NULL ||
		 capn_validate(params.seg->capn) != 0 ||
		 !capn_ok(params.seg->capn))
		return -1;
	else
		in = capn_read32(params, 0);
	capn_write32(results, 0, in * 2);
	return 0;
}

static void fill_u32(void *ctx, capn_ptr params)
{
	capn_write32(params, 0, *(uint32_t *)ctx);
}

int main(void)
{
	struct capn_rpc_conn client, vat;
	struct queue to_vat, to_client;
	uint32_t arg, q, call;
	struct capn msg;
	capn_ptr content;
	int arc;

	memset(&to_vat, 0, sizeof to_vat);
	memset(&to_client, 0, sizeof to_client);
	capn_rpc_init(&client, send_frame, &to_vat);
	capn_rpc_init(&vat, send_frame, &to_client);
	capn_rpc_set_bootstrap(&vat, &calls, doubler);

	q = capn_rpc_send_bootstrap(&client);
	if (q == (uint32_t)-1 || settle(&vat, &client, &to_vat, &to_client) != 0) {
		capn_rpc_free(&client);
		capn_rpc_free(&vat);
		return fail("bootstrap");
	}
	if (!capn_rpc_is_answered(&client, q) || capn_rpc_is_failed(&client, q)) {
		capn_rpc_free(&client);
		capn_rpc_free(&vat);
		return fail("bootstrap answer");
	}

	arg = 21;
	call = capn_rpc_send_call(&client, 0, 0x1234, 1, 8, 1, fill_u32, &arg);
	if (call == (uint32_t)-1 ||
	    settle(&vat, &client, &to_vat, &to_client) != 0) {
		capn_rpc_free(&client);
		capn_rpc_free(&vat);
		return fail("call");
	}
	arc = capn_rpc_answer_content(&client, call, &msg, &content);
	if (arc == 0 && (capn_validate(&msg) != 0 || !capn_ok(&msg))) {
		capn_free(&msg);
		capn_rpc_free(&client);
		capn_rpc_free(&vat);
		return fail("validate");
	}
	if (!capn_rpc_is_answered(&client, call) ||
	    capn_rpc_is_failed(&client, call) || arc != 0 ||
	    capn_read32(content, 0) != 42 || calls != 1) {
		if (arc == 0)
			capn_free(&msg);
		capn_rpc_free(&client);
		capn_rpc_free(&vat);
		return fail("result");
	}
	capn_free(&msg);
	if (capn_rpc_send_finish(&client, call) != 0 ||
	    settle(&vat, &client, &to_vat, &to_client) != 0) {
		capn_rpc_free(&client);
		capn_rpc_free(&vat);
		return fail("finish");
	}
	printf("rpc=42 calls=%d\n", calls);
	capn_rpc_free(&client);
	capn_rpc_free(&vat);
	return 0;
}
