# Security Policy

## Supported versions

The project is a `0.1.x` development snapshot; there are no released stable
versions yet. Only the latest `main` branch is supported with security fixes.
Older commits and development builds are not maintained.

## Reporting a vulnerability

Please do not open a public issue for a vulnerability.

- If GitHub private vulnerability reporting is enabled on the repository, use
  the "Report a vulnerability" button under the repository's **Security** tab.
- Otherwise, contact the maintainer through the GitHub profile associated with
  the repository.

Include as much of the following as possible:

- the affected version or commit;
- the operating system and distribution;
- steps to reproduce, ideally with a minimal sample file;
- the expected and actual behavior, and the impact you believe it has;
- relevant logs, stack traces or screenshots with secrets and private
  information removed.

Never include passwords, tokens, private keys or other secrets in a report.

This is a volunteer project: reports are handled on a best-effort basis and no
response time or fix deadline is guaranteed. Please allow time for a fix before
disclosing the issue publicly.

## Scope

In scope:

- the desktop application (`recoil-model-editor`) and the CLI (`rmodel`);
- file parsers and importers for `.s3o`, `.rmodel`, and imported formats
  (OBJ/MTL, FBX, STL, glTF/GLB, DAE);
- the `.rmodel` ZIP container reader, texture decoding, and the package
  exporter.

Issues of particular interest include crashes, out-of-bounds reads or writes,
integer overflows, unbounded memory allocation, path traversal, and ZIP or
archive handling problems triggered by malformed input files.

Out of scope: vulnerabilities in third-party dependencies themselves (report
those upstream), and issues that require modifying local files or running
already-malicious code by design.
