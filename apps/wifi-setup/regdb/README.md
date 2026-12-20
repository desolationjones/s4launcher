# regulatory.db

The Linux wireless regulatory database ([wireless-regdb](https://git.kernel.org/pub/scm/linux/kernel/git/wens/wireless-regdb.git),
ISC licence, see `LICENSE`), as published in December 2026, signed by its maintainer (the `wens` key, one of the keys
the S-4's kernel trusts). The S-4 ships without it, so the kernel ignores the `country=` line of the Wi-Fi config and
uses world rules, which keep the S-4 off most 5 GHz channels. `region.sh` loads it at boot. The kernel checks the
signature itself; a changed file is refused.

sha256 7e236caecd939c8ec98be4870bf30422f28ffef2565a38aaaa2d9ddabd0c2641  regulatory.db
sha256 50332f0db09b8bcc719235ec4985c27377f2cc2f42abb7b5dcf951866c5a888a  regulatory.db.p7s
