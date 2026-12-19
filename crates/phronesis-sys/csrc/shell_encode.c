/* Build a phronesis ShellCheck with c-capnproto and call phronesis_check_shell.
 * Rust capnp::serialize is a different wire than capn_init_mem. */
#include <capnp_c.h>
#include <phronesis/supervisor.h>
#include <policy.capnp.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <util.capnp.h>

/* capn_text.len is a signed int. A length that does not fit is refused
 * rather than truncated: a truncated word would be judged as a different
 * command. */
static int ctext_checked(const char *s, capn_text *out)
{
	size_t len;

	if (!s)
		s = "";
	len = strlen(s);
	if (len > (size_t)INT_MAX)
		return -1;
	out->len = (int)len;
	out->str = s;
	out->seg = NULL;
	return 0;
}

static int write_msg(struct capn *c, uint8_t **out, size_t *out_len)
{
	uint8_t *buf = NULL;
	size_t cap = 8192U;
	int64_t n;

	*out = NULL;
	*out_len = 0;
	for (;;) {
		buf = malloc(cap);
		if (!buf)
			return -1;
		n = capn_write_mem(c, buf, cap, 0);
		if (n >= 0)
			break;
		free(buf);
		if (cap > 1024U * 1024U / 2U)
			return -1;
		cap *= 2U;
	}
	*out = buf;
	*out_len = (size_t)n;
	return 0;
}

int ljos_phronesis_check_shell(phronesis_supervisor_t *sup,
			       uint64_t agent_hi, uint64_t agent_lo,
			       const char *cwd, const char *const *argv, int argc,
			       uint8_t **out, size_t *out_len)
{
	struct capn c;
	struct ShellCheck sc;
	ShellCheck_ptr root;
	capn_ptr list;
	uint8_t *in = NULL;
	size_t in_len = 0;
	int i;

	if (!out || !out_len)
		return -1;
	*out = NULL;
	*out_len = 0;
	/* A negative count, or words without a vector, is not an argv. */
	if (argc < 0 || (argc > 0 && !argv))
		return -1;
	memset(&c, 0, sizeof(c));
	capn_init_malloc(&c);
	memset(&sc, 0, sizeof(sc));
	sc.agentId.p = new_AgentId(capn_root(&c).seg).p;
	{
		/* The seat that bind recorded. Workspace lookup re-encodes
		 * this pair as 32 lowercase hex digits. */
		struct AgentId id = { .hi = agent_hi, .lo = agent_lo };

		write_AgentId(&id, (AgentId_ptr){ .p = sc.agentId.p });
	}
	if (ctext_checked(cwd ? cwd : "", &sc.cwd) != 0) {
		capn_free(&c);
		return -1;
	}
	list = capn_new_ptr_list(capn_root(&c).seg, argc);
	for (i = 0; i < argc; i++) {
		capn_text word;

		/* A failed write would drop the word and judge a shorter
		 * command. Refuse the check instead. */
		if (ctext_checked(argv[i] ? argv[i] : "", &word) != 0 ||
		    capn_set_text(list, i, word) != 0) {
			capn_free(&c);
			return -1;
		}
	}
#ifdef LJOS_ARGV_RAW_POINTER
	sc.argv = list;
#else
	sc.argv.p = list;
#endif
	root = new_ShellCheck(capn_root(&c).seg);
	write_ShellCheck(&sc, root);
	if (capn_setp(capn_root(&c), 0, root.p) != 0) {
		capn_free(&c);
		return -1;
	}
	if (write_msg(&c, &in, &in_len) != 0) {
		capn_free(&c);
		return -1;
	}
	capn_free(&c);
	phronesis_check_shell(sup, in, in_len, out, out_len);
	free(in);
	return (*out && *out_len) ? 0 : -1;
}

int ljos_phronesis_read_decision(const uint8_t *in, size_t in_len, uint16_t *decision,
				 uint16_t *code, char *reason, size_t reason_len)
{
	struct capn c;
	struct PolicyDecision d;
	PolicyDecision_ptr root;

	if (!in || !in_len || !decision || !code)
		return -1;
	if (reason && reason_len)
		reason[0] = '\0';
	memset(&c, 0, sizeof(c));
	if (capn_init_mem(&c, in, in_len, 0) != 0)
		return -1;
	root.p = capn_getp(capn_root(&c), 0, 1);
	read_PolicyDecision(&d, root);
	*decision = (uint16_t)d.decision;
	*code = (uint16_t)d.code;
	/* The pack's own words for the decision, cut to fit. */
	if (reason && reason_len && d.reason.str && d.reason.len > 0) {
		size_t n = (size_t)d.reason.len;

		if (n > reason_len - 1)
			n = reason_len - 1;
		memcpy(reason, d.reason.str, n);
		reason[n] = '\0';
	}
	capn_free(&c);
	return 0;
}
