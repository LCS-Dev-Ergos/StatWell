# Security

## Report a Vulnerability

Keep sensitive details out of public issues, pull requests and build logs. If **Report a vulnerability** is available in the repository’s **Security** tab, use it to submit a private report.

If the option is unavailable, open a public issue titled **Request for a private security contact**. Ask only how to reach a maintainer privately. Wait for a private channel before sharing technical details.

In the private report, include the affected version or commit, platform, required privileges, expected behavior and observed impact. Describe how to reproduce the issue with a minimal synthetic example. Remove credentials, private paths and identifying data.

## Deployment Boundaries

Keep the [runtime directory](docs/Snapshot-Protocol.md#runtime-directory-and-cache) private to the account running the daemon. Enable [package providers](docs/Package-Providers.md) only with executables you trust. They run with the privileges of the account invoking StatWell.
