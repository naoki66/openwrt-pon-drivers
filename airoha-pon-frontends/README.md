# Airoha PON optical frontends

| Provider | Devices | Calibration source |
| --- | --- | --- |
| `airoha-en7572` | EN7572 | 512-byte BOB NVMEM cell, then `/etc/lddla/en7572_bob.conf` |
| `airoha-paged-bosa` | GN28L95, UX3363 | `APONCAL` NVMEM cell or board firmware |

The EN7572 BOB page holds both optical paths: A0 calibrates the 1G/2.5G
(GPON, EPON) path and A2 the 10G one. A board whose 1G path was never
calibrated carries an empty A0 in flash while A2 is valid, and the driver then
programs the erased register codes on that path. The package therefore installs
the vendor's page for the stock module as `/etc/lddla/en7572_bob.conf`, and the
driver reads it whenever the flash A0 is empty. Flash still wins on a board
with its own A0, `/etc/lddla/bob.conf` and `/etc/en7572_bob.conf` are accepted
as well, and `bob_a0_hex` overrides all of them.
