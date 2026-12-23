# Security Policy

phronesis is an in-process shell policy library. Callers link `libphronesis`
and pass Cap'n Proto messages to the typed C entry points. Each check returns
a decision (`deny`, `allow`, or `prompt`) and a reason code. A protocol
failure denies. The `phronesis-sys` crate compiles that library from vendored
C and embeds the Janet policy pack.

## Supported versions

| Version | Supported |
|---------|-----------|
| 0.4.x   | Yes       |
| < 0.4   | No        |
| main    | Yes       |

## Trust boundaries

- Untrusted shell command strings are parsed through the C and Janet FFI.
  Treat every command line, path, and argument as hostile. The library
  decides allow, deny, or prompt. It does not run the command.
- Embedded policy packs (`policy/shell.janet`, `policy/seat.janet`, and a
  pack named by `PHRONESIS_JANET_PACK`) are the law a check enforces. Load
  only a pack you trust. A pack from an untrusted path is part of the decision.
- Cap'n Proto request and response framing is the product boundary. A
  malformed or truncated message denies. A decode failure is not an allow.
- Static library artifacts (`libphronesis.a` and the schema files shipped
  with a release) are the bits an embedder links. Check the artifact against
  the tag you intend to link. A snapshot build is not a supported release.

## Reporting a vulnerability

Report privately to [rgoswami@ieee.org](mailto:rgoswami@ieee.org). Include the
affected version or commit SHA, a reproducer, and the impact. Do not open a
public GitHub issue.
