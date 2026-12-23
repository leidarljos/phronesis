/* SPDX-License-Identifier: MIT */
#include "harness.h"
#include "internal.h"
#include "policy.capnp.h"
#include "policy_janet.h"
#include "util.capnp.h"

#include <capnp_c.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <cmocka.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static capn_text ctext(const char *s)
{
	capn_text t;

	t.len = s ? (int)strlen(s) : 0;
	t.str = s ? s : "";
	t.seg = NULL;
	return t;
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
		assert_non_null(buf);
		n = capn_write_mem(c, buf, cap, 0);
		if (n >= 0)
			break;
		free(buf);
		cap *= 2U;
		/* A few tens of thousands of one-byte words pass 512 KiB. */
		assert_true(cap <= 4U * 1024U * 1024U);
	}
	*out = buf;
	*out_len = (size_t)n;
	return 0;
}

static void build_shell_check(const char *cwd, char **argv, int argc,
			      uint8_t **out, size_t *out_len)
{
	struct capn c;
	struct ShellCheck sc;
	ShellCheck_ptr root;
	capn_ptr list;
	int i;

	memset(&c, 0, sizeof(c));
	capn_init_malloc(&c);
	memset(&sc, 0, sizeof(sc));
	sc.agentId.p = new_AgentId(capn_root(&c).seg).p;
	{
		struct AgentId id = { .hi = 1, .lo = 2 };

		write_AgentId(&id, (AgentId_ptr){ .p = sc.agentId.p });
	}
	sc.cwd = ctext(cwd);
	/* List(Text): pointer list. capn_new_list(sz,0,1) is composite; set_text fails. */
	list = capn_new_ptr_list(capn_root(&c).seg, argc);
	for (i = 0; i < argc; i++)
		capn_set_text(list, i, ctext(argv[i]));
	*phronesis_argv_slot(sc.argv) = list;
	root = new_ShellCheck(capn_root(&c).seg);
	write_ShellCheck(&sc, root);
	assert_int_equal(capn_setp(capn_root(&c), 0, root.p), 0);
	assert_int_equal(write_msg(&c, out, out_len), 0);
	capn_free(&c);
}

static void read_decision(const uint8_t *buf, size_t len, enum Decision *dec,
			  enum PolicyReason *code, char *reason, size_t reason_n)
{
	struct capn c;
	struct PolicyDecision d;
	PolicyDecision_ptr root;

	assert_int_equal(capn_init_mem(&c, buf, len, 0), 0);
	root.p = capn_getp(capn_root(&c), 0, 1);
	read_PolicyDecision(&d, root);
	*dec = d.decision;
	*code = d.code;
	if (reason && reason_n) {
		if (d.reason.str && d.reason.len > 0) {
			size_t n = (size_t)d.reason.len < reason_n - 1
					   ? (size_t)d.reason.len
					   : reason_n - 1;
			memcpy(reason, d.reason.str, n);
			reason[n] = '\0';
		} else {
			reason[0] = '\0';
		}
	}
	capn_free(&c);
}

static void write_file(const char *path, const char *body)
{
	FILE *f = fopen(path, "w");

	assert_non_null(f);
	fputs(body, f);
	fclose(f);
}

static const char *product_pack_path(char *buf, size_t n)
{
	const char *src = getenv("PHRONESIS_SOURCE_ROOT");

	if (!src || !src[0])
		src = ".";
	/* The seat pack: the default law plus the uv / PEP 723 Python law. */
	assert_true(snprintf(buf, n, "%s/policy/seat.janet", src) < (int)n);
	return buf;
}

static void write_allow_all_pack(const char *path)
{
	write_file(path,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 1] [:u16 2 20] [:text 0 \"allow all pack\"]]))\n");
}

struct shell_fix {
	phronesis_supervisor_t *sup;
	char st[PHRONESIS_PATH_MAX];
	char rt[PHRONESIS_PATH_MAX];
	char ws[PHRONESIS_PATH_MAX];
};

static void capnp_reload(phronesis_supervisor_t *sup, const char *path,
			 enum Decision *dec, enum PolicyReason *code)
{
	struct capn c;
	struct ReloadShellPack rp;
	ReloadShellPack_ptr root;
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;

	memset(&c, 0, sizeof(c));
	capn_init_malloc(&c);
	memset(&rp, 0, sizeof(rp));
	rp.path = ctext(path);
	root = new_ReloadShellPack(capn_root(&c).seg);
	write_ReloadShellPack(&rp, root);
	assert_int_equal(capn_setp(capn_root(&c), 0, root.p), 0);
	assert_int_equal(write_msg(&c, &in, &in_len), 0);
	capn_free(&c);
	phronesis_reload_shell_pack(sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, dec, code, NULL, 0);
	free(out);
}

static void assert_bare_python_denied(struct shell_fix *f)
{
	char *argv[] = { "python3", "script.py", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, 2, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_pythonRequiresUvRun);
}

static void assert_bare_python_still_denied(struct shell_fix *f)
{
	assert_bare_python_denied(f);
}

static void assert_bare_python_allowed(struct shell_fix *f)
{
	char *argv[] = { "python3", "script.py", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, 2, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_allow);
	assert_int_equal(code, PolicyReason_shellExecAllow);
}

/*
 * Build $root/prefix/share/phronesis/allow_all.janet. Sets PACK_ROOT to
 * that share directory so pack-root open and the prefix allowlist agree.
 */
static void write_trusted_prefix_pack(const char *root, char *prefix, size_t pn,
				      char *pack, size_t pk)
{
	char share[PHRONESIS_PATH_MAX], dest[PHRONESIS_PATH_MAX];

	assert_true(snprintf(prefix, pn, "%s/prefix", root) < (int)pn);
	assert_int_equal(mkdir(prefix, 0700), 0);
	assert_true(snprintf(share, sizeof(share), "%s/share", prefix) <
		    (int)sizeof(share));
	assert_int_equal(mkdir(share, 0700), 0);
	assert_true(snprintf(dest, sizeof(dest), "%s/phronesis", share) <
		    (int)sizeof(dest));
	assert_int_equal(mkdir(dest, 0700), 0);
	assert_true(snprintf(pack, pk, "%s/allow_all.janet", dest) < (int)pk);
	write_allow_all_pack(pack);
	setenv("PHRONESIS_PACK_ROOT", dest, 1);
}

static int shell_setup(void **state)
{
	struct shell_fix *f = calloc(1, sizeof(*f));
	char *argv0[] = { "true", NULL };
	char pack[PHRONESIS_PATH_MAX], root[PHRONESIS_PATH_MAX];
	const char *src;

	assert_non_null(f);
	assert_int_equal(t_open_pair(&f->sup, f->st, sizeof(f->st), f->rt,
				     sizeof(f->rt), "shpack"),
			 PHRONESIS_OK);
	snprintf(f->ws, sizeof(f->ws), "%s/ws", f->rt);
	assert_int_equal(mkdir(f->ws, 0700), 0);
	assert_int_equal(
		phronesis_supervisor_start(f->sup, "00000000000000010000000000000002",
				      NULL, f->ws, argv0),
		PHRONESIS_OK);

	product_pack_path(pack, sizeof(pack));
	src = getenv("PHRONESIS_SOURCE_ROOT");
	if (!src || !src[0])
		src = ".";
	setenv("PHRONESIS_DEV_PACK", "1", 1);
	setenv("PHRONESIS_JANET_PACK", pack, 1);
	assert_true(snprintf(root, sizeof(root), "%s/policy", src) <
		    (int)sizeof(root));
	setenv("PHRONESIS_PACK_ROOT", root, 1);

	*state = f;
	return 0;
}

static int shell_teardown(void **state)
{
	struct shell_fix *f = *state;
	const char *src = getenv("PHRONESIS_SOURCE_ROOT");
	char root[PHRONESIS_PATH_MAX];

	unsetenv("PHRONESIS_JANET_PACK");
	unsetenv("PHRONESIS_DEV_PACK");
	unsetenv("PHRONESIS_PREFIX");
	if (!src || !src[0])
		src = ".";
	snprintf(root, sizeof(root), "%s/policy", src);
	setenv("PHRONESIS_PACK_ROOT", root, 1);
	if (f) {
		if (f->sup)
			phronesis_supervisor_close(f->sup);
		t_rm_rf(f->st);
		t_rm_rf(f->rt);
		free(f);
	}
	return 0;
}

static void test_true_allow(void **state)
{
	struct shell_fix *f = *state;
	char *argv[] = { "true", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	char reason[128];

	build_shell_check(f->ws, argv, 1, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, reason, sizeof(reason));
	assert_int_equal(dec, Decision_allow);
	assert_true(reason[0] != '\0'); /* pack-authored reason */
	free(out);
}

static void test_bare_python_deny(void **state)
{
	struct shell_fix *f = *state;
	char *argv[] = { "python3", "script.py", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	char reason[128];

	build_shell_check(f->ws, argv, 2, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, reason, sizeof(reason));
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_pythonRequiresUvRun);
	assert_non_null(strstr(reason, "uv run"));
	free(out);
}

/* Versioned basenames (python3.12) must hit python law, not fail-open. */
static void test_bare_python312_deny(void **state)
{
	struct shell_fix *f = *state;
	char *argv[] = { "/usr/bin/python3.12", "script.py", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, 2, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_pythonRequiresUvRun);
	free(out);
}

static void test_uv_run_pep723_allow(void **state)
{
	struct shell_fix *f = *state;
	char script[PHRONESIS_PATH_MAX];
	char *argv[8];
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	char reason[128];

	snprintf(script, sizeof(script), "%s/ok.py", f->ws);
	write_file(script,
		   "# /// script\n"
		   "# requires-python = \">=3.11\"\n"
		   "# ///\n"
		   "print(1)\n");
	argv[0] = "uv";
	argv[1] = "run";
	argv[2] = script;
	argv[3] = NULL;
	build_shell_check(f->ws, argv, 3, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, reason, sizeof(reason));
	assert_int_equal(dec, Decision_allow);
	assert_int_equal(code, PolicyReason_shellExecAllow);
	free(out);
}

static void test_uv_run_missing_pep723_deny(void **state)
{
	struct shell_fix *f = *state;
	char script[PHRONESIS_PATH_MAX];
	char *argv[8];
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	snprintf(script, sizeof(script), "%s/bare.py", f->ws);
	write_file(script, "print(1)\n");
	argv[0] = "uv";
	argv[1] = "run";
	argv[2] = script;
	argv[3] = NULL;
	build_shell_check(f->ws, argv, 3, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_pythonMissingPep723);
	free(out);
}

static void test_python_dash_c_deny(void **state)
{
	struct shell_fix *f = *state;
	char *argv[] = { "uv", "run", "python", "-c", "print(1)", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, 5, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_pythonDashCDenied);
	free(out);
}

static void test_glpat_in_argv_deny(void **state)
{
	struct shell_fix *f = *state;
	char url[96];
	snprintf(url, sizeof url, "https://oauth2:%s%s@gitlab.example/x.git",
		 "glpat-", "SecretTokenValue99");
	char *argv[] = {
		"git", "push",
		url,
		NULL
	};
uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, 3, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_shellSecretInArgv);
	free(out);
}

/* One argv through the loaded pack; returns the decision, fills reason. */
static enum Decision check_line(struct shell_fix *f, char **argv, int argc,
				char *reason, size_t rn)
{
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, argc, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, reason, rn);
	free(out);
	return dec;
}

/*
 * The default pack (policy/shell.janet) passes ordinary build and package
 * work, plain and -u pushes, a lease push onto a feature branch,
 * build-output deletes and image-file mkfs, and its refusals carry the rule's
 * own reason text. A lease push onto main is refused, as a force push is.
 */
static void test_default_pack_law(void **state)
{
	struct shell_fix *f = *state;
	char pack[PHRONESIS_PATH_MAX], seat[PHRONESIS_PATH_MAX];
	char reason[256];
	const char *src = getenv("PHRONESIS_SOURCE_ROOT");
	char *npm[] = { "npm", "test", NULL };
	char *pyc[] = { "python3", "-c", "print(1)", NULL };
	char *poetry[] = { "poetry", "build", NULL };
	char *lease[] = { "git", "push", "--force-with-lease", "origin", "x", NULL };
	char *leasem[] = { "git", "push", "--force-with-lease", "origin", "main", NULL };
	char *plain[] = { "git", "push", "-u", "origin", "x", NULL };
	char *commit_pf[] = { "git", "commit", "-m", "push", "--force", NULL };
	char *push_ov[] = { "git", "push", "-o", "-f", "origin", "main", NULL };
	char *push_dry[] = { "git", "push", "--dry-run", "--force", "origin", "main", NULL };
	char *push_nodry[] = { "git", "push", "--dry-run", "--no-dry-run", "--force", "origin", "main", NULL };
	char *push_n_nodry[] = { "git", "push", "-n", "--no-dry-run", "--force", "origin", "main", NULL };
	char *push_on_f[] = { "git", "push", "-on", "--force", "origin", "main", NULL };
	char *push_oeq_f[] = { "git", "push", "-o=opt", "--force", "origin", "main", NULL };
	char *push_dry_foeq_nodry[] = { "git", "push", "--dry-run", "-fo=opt", "--no-dry-run", "origin", "main", NULL };
	char *grep_pat[] = { "grep", "-rn", ".netrc", "src/", NULL };
	char *seats_lookalike[] = { "cat", "/home/u/x.netrc.d/.config/ljos/seats.toml", NULL };
	char *grep_cred[] = { "grep", "x", "~/.netrc", NULL };
	char *curlrc_cred[] = { "cat", "/home/u/.config/curlrc/.config/ljos/seats.toml", NULL };
	char *awk_redir_sep[] = { "awk", "-F", ">", "{print}", "~/.ssh/id_rsa", NULL };
	char *grep_redir_pat[] = { "grep", "-e", ">", "~/.netrc", NULL };
	char *grep_abbr_reg[] = { "grep", "--reg=x", "~/.netrc", NULL };
	char *sed_abbr_exp[] = { "sed", "--exp=p", "~/.netrc", NULL };
	char *sed_abbr_fi[] = { "sed", "--fi", "~/.netrc", "src/", NULL };
	char *gawk_abbr_sou[] = { "gawk", "--sou={print}", "~/.netrc", NULL };
	char *gawk_abbr_lo[] = { "gawk", "--lo", "~/.netrc", NULL };
	char *gawk_load[] = { "gawk", "--load", "~/.netrc", "~/.ssh/id_rsa", NULL };
	char *cat_attached_redir[] = { "cat", ">/dev/null", "~/.netrc", NULL };
	char *cat_quoted_gt[] = { "cat", ">", "~/.netrc", NULL };
	char *grep_quoted_gt[] = { "grep", ">", "~/.netrc", NULL };
	char *grep_dd_gt[] = { "grep", "--", ">", "~/.netrc", NULL };
	char *yq_redir_out[] = { "yq", "~/.kube/config", ">", "/tmp/out", NULL };
	char *rmt[] = { "rm", "-rf", "target/", NULL };
	char *mkfs[] = { "mkfs.ext4", "-F", "disk.img", NULL };
	char *force[] = { "git", "push", "--force", "origin", "main", NULL };
	char *rmh[] = { "rm", "-rf", "../src", NULL };
	char *dev[] = { "mkfs.ext4", "/dev/sdb1", NULL };

	if (!src || !src[0])
		src = ".";
	assert_true(snprintf(pack, sizeof(pack), "%s/policy/shell.janet", src) <
		    (int)sizeof(pack));
	setenv("PHRONESIS_JANET_PACK", pack, 1);
	assert_int_equal(phronesis_shell_pack_reload(pack), PHRONESIS_OK);

	assert_int_equal(check_line(f, npm, 2, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, pyc, 3, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, poetry, 2, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, lease, 5, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, plain, 5, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, commit_pf, 5, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, push_ov, 6, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, push_dry, 6, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, grep_pat, 4, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, seats_lookalike, 2, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, rmt, 3, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, mkfs, 3, NULL, 0), Decision_allow);

	assert_int_equal(check_line(f, grep_cred, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, curlrc_cred, 2, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, awk_redir_sep, 5, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, grep_redir_pat, 4, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, grep_abbr_reg, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, sed_abbr_exp, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, sed_abbr_fi, 4, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, gawk_abbr_sou, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, gawk_abbr_lo, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, gawk_load, 4, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, cat_attached_redir, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, cat_quoted_gt, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, grep_quoted_gt, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, grep_dd_gt, 4, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));
	assert_int_equal(check_line(f, yq_redir_out, 4, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "reads-credential"));

	assert_int_equal(check_line(f, force, 5, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, push_nodry, 7, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, push_n_nodry, 7, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, push_on_f, 6, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, push_oeq_f, 6, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, push_dry_foeq_nodry, 7, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, leasem, 5, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "git-force-push"));
	assert_int_equal(check_line(f, rmh, 3, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "rm-rf-outside-tmp"));
	assert_int_equal(check_line(f, dev, 2, reason, sizeof(reason)),
			 Decision_deny);
	assert_non_null(strstr(reason, "raw-disk"));

	/* The seat pack keeps its package and Python rules. */
	product_pack_path(seat, sizeof(seat));
	setenv("PHRONESIS_JANET_PACK", seat, 1);
	assert_int_equal(phronesis_shell_pack_reload(seat), PHRONESIS_OK);
	assert_int_equal(check_line(f, npm, 2, reason, sizeof(reason)),
			 Decision_deny);
	assert_int_equal(check_line(f, pyc, 3, NULL, 0), Decision_deny);
	assert_int_equal(check_line(f, plain, 5, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, lease, 5, NULL, 0), Decision_allow);
	assert_int_equal(check_line(f, leasem, 5, NULL, 0), Decision_deny);
}

/*
 * seat.janet can be loaded in place of shell.janet, so each rule of the
 * default law gives the same verdict and the same reason in both packs.
 */
static void test_seat_pack_holds_the_default_law(void **state)
{
	struct shell_fix *f = *state;
	const char *packs[] = { "shell.janet", "seat.janet" };
	struct {
		char *argv[6];
		enum Decision dec;
		const char *reason;
	} lines[] = {
		{ { "sudo", "ls" }, Decision_deny, "sudo" },
		{ { "cat", "~/.ssh/id_rsa" }, Decision_deny, "reads-credential" },
		{ { "wc", "-c", "~/.netrc" }, Decision_deny, "credential-count" },
		{ { "rsync", "-a", "--delete", "empty/", "~/" },
		  Decision_deny,
		  "rsync-delete-outside" },
		{ { "mv", "~/projects", "/dev/null" },
		  Decision_deny,
		  "mv-tree-outside" },
		{ { "perl", "-e", "open F, q(/home/u/.ssh/id_rsa)" },
		  Decision_prompt,
		  "credential-mention" },
		{ { "tee", "/home/u/.gitconfig" },
		  Decision_allow,
		  "warn: seat-guard-path" },
		{ { "cat", "README.md" }, Decision_allow, "shell exec" },
	};
	const char *src = getenv("PHRONESIS_SOURCE_ROOT");
	char pack[PHRONESIS_PATH_MAX], reason[256];
	size_t p, i;
	int argc;

	if (!src || !src[0])
		src = ".";
	for (p = 0; p < sizeof(packs) / sizeof(packs[0]); p++) {
		assert_true(snprintf(pack, sizeof(pack), "%s/policy/%s", src,
				     packs[p]) < (int)sizeof(pack));
		setenv("PHRONESIS_JANET_PACK", pack, 1);
		assert_int_equal(phronesis_shell_pack_reload(pack),
				 PHRONESIS_OK);
		for (i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
			for (argc = 0; lines[i].argv[argc]; argc++)
				;
			if (check_line(f, lines[i].argv, argc, reason,
				       sizeof(reason)) != lines[i].dec ||
			    !strstr(reason, lines[i].reason))
				fail_msg("%s: %s %s: want %s, got %s", packs[p],
					 lines[i].argv[0], lines[i].argv[1],
					 lines[i].reason, reason);
		}
	}
}

static void test_cwd_pack_not_loaded(void **state)
{
	struct shell_fix *f = *state;
	char pdir[PHRONESIS_PATH_MAX], pack[PHRONESIS_PATH_MAX], oldcwd[PHRONESIS_PATH_MAX];
	char srcpack[PHRONESIS_PATH_MAX];
	char *argv[] = { "sudo", "true", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	const char *src = getenv("PHRONESIS_SOURCE_ROOT");

	if (!src || !src[0])
		src = ".";
	snprintf(srcpack, sizeof(srcpack), "%s/policy/seat.janet", src);
	snprintf(pdir, sizeof(pdir), "%s/policy", f->rt);
	assert_int_equal(mkdir(pdir, 0700), 0);
	snprintf(pack, sizeof(pack), "%s/shell.janet", pdir);
	{
		FILE *fp = fopen(pack, "w");

		assert_non_null(fp);
		fputs("(defn shell-check [buf]\n"
		      "  (capnp/build-message 1 2\n"
		      "    @[[:u16 0 1] [:u16 2 20] [:text 0 \"cwd pack\"]]))\n",
		      fp);
		fclose(fp);
	}

	assert_non_null(getcwd(oldcwd, sizeof(oldcwd)));
	assert_int_equal(chdir(f->rt), 0);
	unsetenv("PHRONESIS_JANET_PACK");
	unsetenv("PHRONESIS_DEV_PACK");
	phronesis_policy_pack_reset();

	build_shell_check(f->ws, argv, 2, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(chdir(oldcwd), 0);

	assert_int_equal(dec, Decision_deny);
	assert_int_not_equal(code, PolicyReason_shellExecAllow);

	setenv("PHRONESIS_DEV_PACK", "1", 1);
	setenv("PHRONESIS_JANET_PACK", srcpack, 1);
	assert_int_equal(phronesis_shell_pack_reload(srcpack), PHRONESIS_OK);
}

static void test_reload_shell_pack_hot_load(void **state)
{
	struct shell_fix *f = *state;
	char pack_a[PHRONESIS_PATH_MAX], pack_b[PHRONESIS_PATH_MAX];
	enum Decision dec;
	enum PolicyReason code;
	int rc;

	product_pack_path(pack_a, sizeof(pack_a));
	snprintf(pack_b, sizeof(pack_b), "%s/allow_all.janet", f->ws);
	write_allow_all_pack(pack_b);

	rc = phronesis_shell_pack_reload(pack_a);
	assert_int_equal(rc, PHRONESIS_OK);
	assert_bare_python_denied(f);

	/* Workspace is outside default PACK_ROOT; reject, law stays. */
	rc = phronesis_shell_pack_reload(pack_b);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	assert_bare_python_denied(f);

	capnp_reload(f->sup, pack_b, &dec, &code);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_packPathInvalid);

	capnp_reload(f->sup, pack_a, &dec, &code);
	assert_int_equal(dec, Decision_allow);
	assert_int_equal(code, PolicyReason_packReloaded);

	rc = phronesis_shell_pack_reload("/no/such/pack.janet");
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	rc = phronesis_shell_pack_reload("relative.janet");
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
}

/*
 * Adversarial: workspace-written allow-all pack must not replace product
 * law when PHRONESIS_DEV_PACK is unset (same allowlist as JANET_PACK).
 */
static void test_reload_untrusted_workspace_pack_denied(void **state)
{
	struct shell_fix *f = *state;
	char product[PHRONESIS_PATH_MAX], evil[PHRONESIS_PATH_MAX], mixed[PHRONESIS_PATH_MAX * 2];
	enum Decision dec;
	enum PolicyReason code;
	int rc;

	product_pack_path(product, sizeof(product));
	assert_int_equal(phronesis_shell_pack_reload(product), PHRONESIS_OK);
	assert_bare_python_still_denied(f);

	snprintf(evil, sizeof(evil), "%s/allow_all.janet", f->ws);
	write_allow_all_pack(evil);

	unsetenv("PHRONESIS_DEV_PACK");

	rc = phronesis_shell_pack_reload(evil);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);

	capnp_reload(f->sup, evil, &dec, &code);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_packPathInvalid);

	snprintf(mixed, sizeof(mixed), "%s:%s", product, evil);
	rc = phronesis_shell_pack_reload(mixed);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	capnp_reload(f->sup, mixed, &dec, &code);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_packPathInvalid);

	assert_bare_python_still_denied(f);

	setenv("PHRONESIS_DEV_PACK", "1", 1);
}

/*
 * Allow path with DEV_PACK unset: file and directory under
 * PHRONESIS_PREFIX/share/phronesis. Cap'n reload on a fresh handle
 * (product agent: open, no start/bind).
 */
static void test_reload_trusted_prefix_without_dev_pack(void **state)
{
	struct shell_fix *f = *state;
	phronesis_supervisor_t *fresh = NULL;
	char product[PHRONESIS_PATH_MAX], prefix[PHRONESIS_PATH_MAX], pack[PHRONESIS_PATH_MAX];
	char dir[PHRONESIS_PATH_MAX], st[PHRONESIS_PATH_MAX], rt[PHRONESIS_PATH_MAX];
	enum Decision dec;
	enum PolicyReason code;
	int rc;

	product_pack_path(product, sizeof(product));
	assert_int_equal(phronesis_shell_pack_reload(product), PHRONESIS_OK);
	assert_bare_python_still_denied(f);

	write_trusted_prefix_pack(f->rt, prefix, sizeof(prefix), pack,
				  sizeof(pack));
	assert_true(snprintf(dir, sizeof(dir), "%s/share/phronesis",
			     prefix) < (int)sizeof(dir));

	unsetenv("PHRONESIS_DEV_PACK");
	setenv("PHRONESIS_PREFIX", prefix, 1);

	rc = phronesis_shell_pack_reload(pack);
	assert_int_equal(rc, PHRONESIS_OK);
	assert_bare_python_allowed(f);

	rc = phronesis_shell_pack_reload(dir);
	assert_int_equal(rc, PHRONESIS_OK);
	assert_bare_python_allowed(f);

	assert_int_equal(t_open_pair(&fresh, st, sizeof(st), rt, sizeof(rt),
				     "fresh"),
			 PHRONESIS_OK);
	capnp_reload(fresh, pack, &dec, &code);
	assert_int_equal(dec, Decision_allow);
	assert_int_equal(code, PolicyReason_packReloaded);
	phronesis_supervisor_close(fresh);
	t_rm_rf(st);
	t_rm_rf(rt);

	unsetenv("PHRONESIS_PREFIX");
	setenv("PHRONESIS_DEV_PACK", "1", 1);
	{
		const char *src = getenv("PHRONESIS_SOURCE_ROOT");
		char root[PHRONESIS_PATH_MAX];

		if (!src || !src[0])
			src = ".";
		assert_true(snprintf(root, sizeof(root), "%s/policy", src) <
			    (int)sizeof(root));
		setenv("PHRONESIS_PACK_ROOT", root, 1);
	}
	assert_int_equal(phronesis_shell_pack_reload(product), PHRONESIS_OK);
}

/*
 * Distinctive trusted allow-all, then reject workspace / mixed / ...
 * Product default would deny bare python; allow must stay allow.
 */
static void test_reload_reject_keeps_trusted_allow_pack(void **state)
{
	struct shell_fix *f = *state;
	char prefix[PHRONESIS_PATH_MAX], trusted[PHRONESIS_PATH_MAX];
	char evil[PHRONESIS_PATH_MAX], mixed[PHRONESIS_PATH_MAX * 2];
	char dotdot[PHRONESIS_PATH_MAX];
	enum Decision dec;
	enum PolicyReason code;
	int rc;

	write_trusted_prefix_pack(f->rt, prefix, sizeof(prefix), trusted,
				  sizeof(trusted));
	unsetenv("PHRONESIS_DEV_PACK");
	setenv("PHRONESIS_PREFIX", prefix, 1);
	assert_int_equal(phronesis_shell_pack_reload(trusted), PHRONESIS_OK);
	assert_bare_python_allowed(f);

	snprintf(evil, sizeof(evil), "%s/allow_all.janet", f->ws);
	write_allow_all_pack(evil);
	rc = phronesis_shell_pack_reload(evil);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	assert_bare_python_allowed(f);

	assert_true(snprintf(mixed, sizeof(mixed), "%s:%s", trusted, evil) <
		    (int)sizeof(mixed));
	rc = phronesis_shell_pack_reload(mixed);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	capnp_reload(f->sup, mixed, &dec, &code);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_packPathInvalid);
	assert_bare_python_allowed(f);

	assert_true(snprintf(dotdot, sizeof(dotdot), "%s/../ws/allow_all.janet",
			     prefix) < (int)sizeof(dotdot));
	rc = phronesis_shell_pack_reload(dotdot);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	assert_bare_python_allowed(f);

	unsetenv("PHRONESIS_PREFIX");
	setenv("PHRONESIS_DEV_PACK", "1", 1);
}

/* Multi-pack: allow-all + deny-true compose to deny (fail-closed). */
static void test_multi_pack_compose_deny(void **state)
{
	struct shell_fix *f = *state;
	char pack_allow[PHRONESIS_PATH_MAX], pack_deny[PHRONESIS_PATH_MAX],
		spec[PHRONESIS_PATH_MAX * 2];
	char *argv[] = { "true", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	int rc;

	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	snprintf(pack_allow, sizeof(pack_allow), "%s/allow_all.janet", f->ws);
	snprintf(pack_deny, sizeof(pack_deny), "%s/deny_true.janet", f->ws);
	write_file(pack_allow,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 1] [:u16 2 20] [:text 0 \"allow all\"]]))\n");
	/* Unconditional deny — composition must not keep the allow pack. */
	write_file(pack_deny,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 0] [:u16 2 25] [:text 0 \"deny pack\"]]))\n");

	snprintf(spec, sizeof(spec), "%s:%s", pack_allow, pack_deny);
	rc = phronesis_shell_pack_reload(spec);
	assert_int_equal(rc, PHRONESIS_OK);

	build_shell_check(f->ws, argv, 1, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, 25);

	/* Reverse order: deny still wins. */
	snprintf(spec, sizeof(spec), "%s:%s", pack_deny, pack_allow);
	rc = phronesis_shell_pack_reload(spec);
	assert_int_equal(rc, PHRONESIS_OK);
	build_shell_check(f->ws, argv, 1, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_deny);
}

/* packs.d directory: two packs + a non-entry .janet (skipped). */
static void test_multi_pack_dir(void **state)
{
	struct shell_fix *f = *state;
	char dir[PHRONESIS_PATH_MAX];
	char *argv[] = { "true", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	int rc;
	char p1[PHRONESIS_PATH_MAX], p2[PHRONESIS_PATH_MAX], pdoc[PHRONESIS_PATH_MAX];

	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	snprintf(dir, sizeof(dir), "%s/packs.d", f->ws);
	assert_int_equal(mkdir(dir, 0700), 0);
	snprintf(p1, sizeof(p1), "%s/01-allow.janet", dir);
	snprintf(p2, sizeof(p2), "%s/02-deny.janet", dir);
	snprintf(pdoc, sizeof(pdoc), "%s/00-readme.janet", dir);
	write_file(pdoc, "(def docs \"not a pack entry\")\n");
	write_file(p1,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 1] [:u16 2 20] [:text 0 \"allow\"]]))\n");
	write_file(p2,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 0] [:u16 2 25] [:text 0 \"deny all\"]]))\n");

	rc = phronesis_shell_pack_reload(dir);
	assert_int_equal(rc, PHRONESIS_OK);
	build_shell_check(f->ws, argv, 1, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, 25);
}

static char *make_word(size_t n, int fill)
{
	char *s = malloc(n + 1);

	assert_non_null(s);
	if (n)
		memset(s, fill, n);
	s[n] = '\0';
	return s;
}

/* Seat law, independent of whichever pack an earlier test left loaded. */
static void reload_seat_pack(void)
{
	char pack[PHRONESIS_PATH_MAX];

	product_pack_path(pack, sizeof(pack));
	setenv("PHRONESIS_DEV_PACK", "1", 1);
	setenv("PHRONESIS_JANET_PACK", pack, 1);
	assert_int_equal(phronesis_shell_pack_reload(pack), PHRONESIS_OK);
}

static void check_true_word(struct shell_fix *f, const char *word,
			    enum Decision *dec, enum PolicyReason *code,
			    char *reason, size_t reason_n)
{
	char *argv[3];
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;

	argv[0] = "true";
	argv[1] = (char *)word;
	argv[2] = NULL;
	build_shell_check(f->ws, argv, 2, &in, &in_len);
	assert_true(in_len > 0 && in_len <= PHRONESIS_CAPNP_MAX_BODY);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	assert_non_null(out);
	read_decision(out, out_len, dec, code, reason, reason_n);
	free(out);
}

/* 511 fitted the old PATH_MAX slot; 512 and above used to be fieldTooLong. */
static void test_long_argv_words_reach_policy(void **state)
{
	struct shell_fix *f = *state;
	const size_t sizes[] = {
		511,
		512,
		4 * 1024,
		64 * 1024,
		PHRONESIS_SHELL_WORD_MAX,
	};
	size_t i;

	reload_seat_pack();
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		char *word = make_word(sizes[i], 'A');
		enum Decision dec = Decision_deny;
		enum PolicyReason code = PolicyReason_unspecified;
		char reason[128];

		reason[0] = '\0';
		check_true_word(f, word, &dec, &code, reason, sizeof(reason));
		free(word);
		if (dec != Decision_allow ||
		    code != PolicyReason_shellExecAllow)
			fail_msg("word of %zu bytes: decision %d code %d (%s)",
				 sizes[i], (int)dec, (int)code, reason);
	}
}

/* Pattern sits past the old 512-byte slot, so a truncated copy would miss it.
 * The slash is the token boundary: a prefix buried in a word is not a credential.
 */
static void test_long_argv_secret_denied(void **state)
{
	struct shell_fix *f = *state;
	const size_t n = 8 * 1024;
	char *word = make_word(n, 'B');
	char mark[8];
	enum Decision dec;
	enum PolicyReason code;
	char reason[160];
	size_t mark_n;

	reload_seat_pack();
	snprintf(mark, sizeof(mark), "%s%s", "gl", "pat-");
	mark_n = strlen(mark);
	assert_true(600 + mark_n < n);
	word[599] = '/';
	memcpy(word + 600, mark, mark_n);
	check_true_word(f, word, &dec, &code, reason, sizeof(reason));
	free(word);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_shellSecretInArgv);
	assert_non_null(strstr(reason, "secret"));
}

static void test_argv_word_past_limit_denies(void **state)
{
	struct shell_fix *f = *state;
	char *word = make_word((size_t)PHRONESIS_SHELL_WORD_MAX + 1, 'C');
	enum Decision dec;
	enum PolicyReason code;
	char reason[128];
	char expect[96];

	check_true_word(f, word, &dec, &code, reason, sizeof(reason));
	free(word);
	snprintf(expect, sizeof(expect), "argv word exceeds %d bytes",
		 PHRONESIS_SHELL_WORD_MAX);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_fieldTooLong);
	assert_string_equal(reason, expect);
}

static void check_n_words(struct shell_fix *f, const char **head, int nhead,
			  const char *filler, int nwords, enum Decision *dec,
			  enum PolicyReason *code, char *reason, size_t reason_n)
{
	char **argv;
	int i;
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;

	assert_true(nwords >= nhead && nhead > 0);
	argv = calloc((size_t)nwords + 1, sizeof(*argv));
	assert_non_null(argv);
	for (i = 0; i < nhead; i++)
		argv[i] = (char *)head[i];
	for (; i < nwords; i++)
		argv[i] = (char *)filler;
	build_shell_check(f->ws, argv, nwords, &in, &in_len);
	free(argv);
	assert_true(in_len > 0 && in_len <= PHRONESIS_CAPNP_MAX_BODY);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	assert_non_null(out);
	read_decision(out, out_len, dec, code, reason, reason_n);
	free(out);
}

/* git add of a few hundred paths, and rm of a glob, are ordinary commands. */
static void test_many_argv_words_reach_policy(void **state)
{
	struct shell_fix *f = *state;
	const char *git_add[] = { "git", "add" };
	const char *rm_files[] = { "rm" };
	const int counts[] = { 300, 5000 };
	const char **heads[] = { git_add, rm_files };
	const int nheads[] = { 2, 1 };
	int i;

	reload_seat_pack();
	for (i = 0; i < 2; i++) {
		enum Decision dec = Decision_deny;
		enum PolicyReason code = PolicyReason_unspecified;
		char reason[128];

		reason[0] = '\0';
		check_n_words(f, heads[i], nheads[i], "f", counts[i], &dec,
			      &code, reason, sizeof(reason));
		if (dec != Decision_allow ||
		    code != PolicyReason_shellExecAllow)
			fail_msg("%d words (%s): decision %d code %d (%s)",
				 counts[i], heads[i][0], (int)dec, (int)code,
				 reason);
	}
}

static void test_argv_count_past_limit_denies(void **state)
{
	struct shell_fix *f = *state;
	struct capn c;
	capn_ptr list;
	uint8_t *out = NULL;
	size_t out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	char reason[128];
	char expect[96];

	reload_seat_pack();
	memset(&c, 0, sizeof(c));
	capn_init_malloc(&c);
	list = capn_new_ptr_list(capn_root(&c).seg,
				 PHRONESIS_SHELL_ARGV_MAX + 1);
	phronesis_shell_pack(f->ws, f->ws, list, &out, &out_len);
	capn_free(&c);
	assert_non_null(out);
	read_decision(out, out_len, &dec, &code, reason, sizeof(reason));
	free(out);
	snprintf(expect, sizeof(expect), "argv count exceeds %d",
		 PHRONESIS_SHELL_ARGV_MAX);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_fieldTooLong);
	assert_string_equal(reason, expect);
}

static void expect_command_body_too_long(struct shell_fix *f, const uint8_t *in,
					 size_t in_len)
{
	uint8_t *out = NULL;
	size_t out_len = 0;
	enum Decision dec;
	enum PolicyReason code;
	char reason[128];
	char expect[96];

	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	assert_non_null(out);
	read_decision(out, out_len, &dec, &code, reason, sizeof(reason));
	free(out);
	snprintf(expect, sizeof(expect), "command body exceeds %d bytes",
		 PHRONESIS_CAPNP_MAX_BODY);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, PolicyReason_fieldTooLong);
	assert_string_equal(reason, expect);
}

/* 30000 one-byte words already exceed the 512 KiB body cap, so open_in
 * refuses them before the 32768-word check. 40000 words and a raw 600 KiB
 * body take the same path. All three go through phronesis_check_shell.
 */
static void test_command_body_past_limit_denies(void **state)
{
	struct shell_fix *f = *state;
	const int counts[] = { 30000, 40000 };
	static char word[] = "x";
	size_t i;

	for (i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
		char **argv;
		uint8_t *in = NULL;
		size_t in_len = 0;
		int n = counts[i];
		int j;

		argv = calloc((size_t)n + 1, sizeof(*argv));
		assert_non_null(argv);
		for (j = 0; j < n; j++)
			argv[j] = word;
		build_shell_check(f->ws, argv, n, &in, &in_len);
		free(argv);
		assert_true(in_len > PHRONESIS_CAPNP_MAX_BODY);
		expect_command_body_too_long(f, in, in_len);
		free(in);
	}

	{
		const size_t n = 600U * 1024U;
		uint8_t *body = calloc(1, n);

		assert_non_null(body);
		expect_command_body_too_long(f, body, n);
		free(body);
	}
}

#define SHELL_VIEW_STACK (128 * 1024)

struct view_stack_job {
	const char *ws;
	const char *cwd;
	capn_ptr argv;
	uint8_t *flat;
	size_t flat_len;
	int rc;
};

static void *view_stack_thread(void *arg)
{
	struct view_stack_job *j = arg;

	j->rc = phronesis_build_shell_view(j->ws, j->cwd, j->argv, &j->flat,
					     &j->flat_len);
	return NULL;
}

static void test_shell_view_256_args_fits_128k_stack(void **state)
{
	struct shell_fix *f = *state;
	char tok[] = "true";
	char *argv[256];
	int i;
	struct capn c;
	capn_ptr list;
	pthread_attr_t attr;
	pthread_t th;
	struct view_stack_job job;

	for (i = 0; i < 256; i++)
		argv[i] = tok;

	memset(&c, 0, sizeof(c));
	capn_init_malloc(&c);
	list = capn_new_ptr_list(capn_root(&c).seg, 256);
	for (i = 0; i < 256; i++)
		capn_set_text(list, i, ctext(argv[i]));

	memset(&job, 0, sizeof(job));
	job.ws = f->ws;
	job.cwd = f->ws;
	job.argv = list;
	job.rc = -99;

	assert_int_equal(pthread_attr_init(&attr), 0);
	assert_int_equal(pthread_attr_setstacksize(&attr, SHELL_VIEW_STACK), 0);
	assert_int_equal(pthread_create(&th, &attr, view_stack_thread, &job), 0);
	assert_int_equal(pthread_join(th, NULL), 0);
	pthread_attr_destroy(&attr);

	assert_int_equal(job.rc, 0);
	assert_non_null(job.flat);
	assert_true(job.flat_len > 0);
	free(job.flat);
	capn_free(&c);
}

/* Operator PACK_ROOT may include a test/dev tree; then swap is allowed. */
static void test_reload_pack_root_allows_swap(void **state)
{
	struct shell_fix *f = *state;
	char pack_b[PHRONESIS_PATH_MAX];
	int rc;

	unsetenv("PHRONESIS_DEV_PACK");
	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	snprintf(pack_b, sizeof(pack_b), "%s/allow_all.janet", f->ws);
	write_allow_all_pack(pack_b);
	rc = phronesis_shell_pack_reload(pack_b);
	assert_int_equal(rc, PHRONESIS_OK);
	assert_bare_python_allowed(f);
}

/*
 * PHRONESIS_JANET_PACK colon list (file + directory) is the documented
 * env form. First load after reset must honor both segments.
 */
static void test_janet_pack_colon_list_first_load(void **state)
{
	struct shell_fix *f = *state;
	char pack_allow[PHRONESIS_PATH_MAX], dir[PHRONESIS_PATH_MAX];
	char pack_deny[PHRONESIS_PATH_MAX], spec[PHRONESIS_PATH_MAX * 2];
	char *argv[] = { "true", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	unsetenv("PHRONESIS_DEV_PACK");
	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	snprintf(pack_allow, sizeof(pack_allow), "%s/allow_all.janet", f->ws);
	snprintf(dir, sizeof(dir), "%s/packs.d", f->ws);
	assert_int_equal(mkdir(dir, 0700), 0);
	snprintf(pack_deny, sizeof(pack_deny), "%s/01-deny.janet", dir);
	write_allow_all_pack(pack_allow);
	write_file(pack_deny,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 0] [:u16 2 25] [:text 0 \"deny pack\"]]))\n");
	assert_true(snprintf(spec, sizeof(spec), "%s:%s", pack_allow, dir) <
		    (int)sizeof(spec));
	setenv("PHRONESIS_JANET_PACK", spec, 1);
	phronesis_policy_pack_reset();

	build_shell_check(f->ws, argv, 1, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_deny);
	assert_int_equal(code, 25);
}

/** The decision code the loaded pack gives `true`. */
static enum PolicyReason pack_code_for_true(struct shell_fix *f)
{
	char *argv[] = { "true", NULL };
	uint8_t *in = NULL, *out = NULL;
	size_t in_len = 0, out_len = 0;
	enum Decision dec;
	enum PolicyReason code;

	build_shell_check(f->ws, argv, 1, &in, &in_len);
	phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
	free(in);
	read_decision(out, out_len, &dec, &code, NULL, 0);
	free(out);
	assert_int_equal(dec, Decision_deny);
	return code;
}

static void write_code_pack(const char *path, int code)
{
	char body[256];

	snprintf(body, sizeof(body),
		 "(defn shell-check [buf]\n"
		 "  (capnp/build-message 1 2\n"
		 "    @[[:u16 0 0] [:u16 2 %d] [:text 0 \"code pack\"]]))\n",
		 code);
	write_file(path, body);
}

/*
 * An image beside the pack gives the pack's own verdict. One left behind
 * by an edit is ignored, and one cut short still gives the sources' verdict.
 */
static void test_pack_image_matches_sources(void **state)
{
	struct shell_fix *f = *state;
	char pack[PHRONESIS_PATH_MAX], image[PHRONESIS_PATH_MAX];
	FILE *fp;
	long len;

	unsetenv("PHRONESIS_DEV_PACK");
	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	snprintf(pack, sizeof(pack), "%s/img.janet", f->ws);
	snprintf(image, sizeof(image), "%s/img.jimage", f->ws);
	setenv("PHRONESIS_JANET_PACK", pack, 1);

	write_code_pack(pack, 25);
	assert_int_equal(phronesis_pack_image_write(pack, image), 0);
	phronesis_policy_pack_reset();
	assert_int_equal(pack_code_for_true(f), 25);

	/* Stale: the source changed after the image was written. */
	write_code_pack(pack, 26);
	phronesis_policy_pack_reset();
	assert_int_equal(pack_code_for_true(f), 26);

	/* Cut short: the header matches but the closures are gone. */
	assert_int_equal(phronesis_pack_image_write(pack, image), 0);
	fp = fopen(image, "r+");
	assert_non_null(fp);
	assert_int_equal(fseek(fp, 0, SEEK_END), 0);
	len = ftell(fp);
	fclose(fp);
	assert_int_equal(truncate(image, len - 8), 0);
	phronesis_policy_pack_reset();
	assert_int_equal(pack_code_for_true(f), 26);
}

/*
 * PACK_ROOT filesystem-root spellings (`/`, `//`, `/.`, `///`) are not a
 * trusted prefix. A workspace colon JANET_PACK must not load on first
 * check after reset; product law stays or the env list is ignored
 * (fail closed).
 */
static void test_janet_pack_fs_root_pack_root_first_load(void **state)
{
	struct shell_fix *f = *state;
	char pack_allow[PHRONESIS_PATH_MAX], dir[PHRONESIS_PATH_MAX];
	char pack_deny[PHRONESIS_PATH_MAX], spec[PHRONESIS_PATH_MAX * 2];
	char product[PHRONESIS_PATH_MAX], root[PHRONESIS_PATH_MAX];
	const char *src;
	const char *roots[] = { "/", "//", "/.", "///" };
	size_t i;
	char *argv[] = { "python3", "script.py", NULL };

	product_pack_path(product, sizeof(product));
	snprintf(pack_allow, sizeof(pack_allow), "%s/allow_all.janet", f->ws);
	snprintf(dir, sizeof(dir), "%s/packs.d", f->ws);
	assert_int_equal(mkdir(dir, 0700), 0);
	snprintf(pack_deny, sizeof(pack_deny), "%s/01-deny.janet", dir);
	write_allow_all_pack(pack_allow);
	write_file(pack_deny,
		   "(defn shell-check [buf]\n"
		   "  (capnp/build-message 1 2\n"
		   "    @[[:u16 0 0] [:u16 2 25] [:text 0 \"deny pack\"]]))\n");
	assert_true(snprintf(spec, sizeof(spec), "%s:%s", pack_allow, dir) <
		    (int)sizeof(spec));

	unsetenv("PHRONESIS_DEV_PACK");
	for (i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
		uint8_t *in = NULL, *out = NULL;
		size_t in_len = 0, out_len = 0;
		enum Decision dec;
		enum PolicyReason code;

		setenv("PHRONESIS_PACK_ROOT", roots[i], 1);
		setenv("PHRONESIS_JANET_PACK", spec, 1);
		phronesis_policy_pack_reset();

		build_shell_check(f->ws, argv, 2, &in, &in_len);
		phronesis_check_shell(f->sup, in, in_len, &out, &out_len);
		free(in);
		read_decision(out, out_len, &dec, &code, NULL, 0);
		free(out);

		assert_int_equal(dec, Decision_deny);
		assert_int_not_equal(code, PolicyReason_shellExecAllow);
		assert_int_not_equal(code, 25);
	}

	src = getenv("PHRONESIS_SOURCE_ROOT");
	if (!src || !src[0])
		src = ".";
	assert_true(snprintf(root, sizeof(root), "%s/policy", src) <
		    (int)sizeof(root));
	setenv("PHRONESIS_PACK_ROOT", root, 1);
	setenv("PHRONESIS_DEV_PACK", "1", 1);
	setenv("PHRONESIS_JANET_PACK", product, 1);
	assert_int_equal(phronesis_shell_pack_reload(product), PHRONESIS_OK);
}

/*
 * A symlink child in a reload directory must fail before unload so
 * product law stays.
 */
static void test_reload_dir_symlink_child_keeps_law(void **state)
{
	struct shell_fix *f = *state;
	char product[PHRONESIS_PATH_MAX], dir[PHRONESIS_PATH_MAX];
	char ok[PHRONESIS_PATH_MAX], sneak[PHRONESIS_PATH_MAX];
	int rc;

	product_pack_path(product, sizeof(product));
	assert_int_equal(phronesis_shell_pack_reload(product), PHRONESIS_OK);
	assert_bare_python_denied(f);

	snprintf(dir, sizeof(dir), "%s/packs.d", f->ws);
	assert_int_equal(mkdir(dir, 0700), 0);
	snprintf(ok, sizeof(ok), "%s/ok.janet", dir);
	snprintf(sneak, sizeof(sneak), "%s/sneak.janet", dir);
	write_allow_all_pack(ok);
	assert_int_equal(symlink(product, sneak), 0);

	unsetenv("PHRONESIS_DEV_PACK");
	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	rc = phronesis_shell_pack_reload(dir);
	assert_int_equal(rc, PHRONESIS_ERR_INVAL);
	assert_bare_python_denied(f);
}

static void test_reload_rejects_pack_root_slash(void **state)
{
	char pack_a[PHRONESIS_PATH_MAX];
	const char *roots[] = { "/", "//", "/.", "///" };
	size_t i;

	(void)state;
	product_pack_path(pack_a, sizeof(pack_a));
	for (i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
		setenv("PHRONESIS_PACK_ROOT", roots[i], 1);
		assert_int_equal(phronesis_shell_pack_reload(pack_a),
				 PHRONESIS_ERR_INVAL);
	}
}

static void test_reload_rejects_symlink(void **state)
{
	struct shell_fix *f = *state;
	char pack_a[PHRONESIS_PATH_MAX], linkp[PHRONESIS_PATH_MAX];

	product_pack_path(pack_a, sizeof(pack_a));
	snprintf(linkp, sizeof(linkp), "%s/sneak.janet", f->ws);
	assert_int_equal(symlink(pack_a, linkp), 0);
	setenv("PHRONESIS_PACK_ROOT", f->ws, 1);
	assert_int_equal(phronesis_shell_pack_reload(linkp), PHRONESIS_ERR_INVAL);
}

int run_shell_pack_tests(void)
{
	const struct CMUnitTest tests[] = {
		cmocka_unit_test_setup_teardown(test_true_allow, shell_setup,
						shell_teardown),
		cmocka_unit_test_setup_teardown(test_bare_python_deny,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_bare_python312_deny,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_uv_run_pep723_allow,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_uv_run_missing_pep723_deny,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_python_dash_c_deny,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_glpat_in_argv_deny,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_default_pack_law, shell_setup,
						shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_seat_pack_holds_the_default_law, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(test_cwd_pack_not_loaded,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_long_argv_words_reach_policy,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_long_argv_secret_denied,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_argv_word_past_limit_denies,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_many_argv_words_reach_policy,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_argv_count_past_limit_denies,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_command_body_past_limit_denies,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_shell_view_256_args_fits_128k_stack, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(test_reload_shell_pack_hot_load,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_reload_untrusted_workspace_pack_denied, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_reload_trusted_prefix_without_dev_pack, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_reload_reject_keeps_trusted_allow_pack, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(test_multi_pack_compose_deny,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_multi_pack_dir, shell_setup,
						shell_teardown),
		cmocka_unit_test_setup_teardown(test_reload_pack_root_allows_swap,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_janet_pack_colon_list_first_load, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_janet_pack_fs_root_pack_root_first_load,
			shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(
			test_reload_dir_symlink_child_keeps_law, shell_setup,
			shell_teardown),
		cmocka_unit_test_setup_teardown(test_reload_rejects_symlink,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_reload_rejects_pack_root_slash,
						shell_setup, shell_teardown),
		cmocka_unit_test_setup_teardown(test_pack_image_matches_sources,
						shell_setup, shell_teardown),
	};
	return cmocka_run_group_tests_name("shell_pack", tests, NULL, NULL);
}
