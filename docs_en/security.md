# Passwords and permissions

Use a disposable VM without private files, incoming port forwards or host disks. The live `user` and `root` accounts have empty passwords. After normal [installation](installer.md), use the selected account (default `kyro`) for routine work. Root can overwrite disks and load arbitrary code via `/dev/lkm`.

## Managing accounts

As root, run `useradd alex`. The new entry starts locked with `*`. Run `passwd alex` and enter the same password twice to enable login. Use 8–63 printable ASCII characters. Keep passwords off the command line. Running `passwd` without a name changes the root password. Both commands require root. Names allow up to 31 ASCII letters, digits, underscores and hyphens, with no leading hyphen.

Login requires a valid user and a corresponding `/etc/shadow` entry. Missing or locked entries deny access. An explicitly empty password field permits passwordless login. Shadow has mode 0600. Password replacement creates a private temporary file and renames it over the original.

The [account library](../userspace/lib/libc/account.c) uses Monocypher Argon2id with 19 MiB, two passes, one lane and a random 16-byte salt. The `$kyro-argon2id$` format uses KyroOS hexadecimal fields. Successful legacy salted SHA-256 authentication attempts a migration. If migration fails, reset the password using `passwd`.

Older checkpoints and the original boot files remain on disk. Disk encryption and boot file authentication are unavailable. Recovery can roll back password changes. Treat third-party modules and packages as privileged code. Review [KPM](kpm.md) and [TLS limits](tls_https_status.md).
