# Compatibility

What the runtime has been shown to do against the reference, the original microcode running in `usim` (plan.md section 7): each entry names the check, the command that makes it and the reference it was made against. Catalog status lives in `profiles/100/catalog/`; open gaps in `TODO.md`.

No entry stands until the microcode engine runs; plan packages from S2.7 on add its checks.

## Facts whose only source is usim

These `profiles/100/devices.json` entries have status `oracle-only`: T0
agrees with the reference on them by derivation, so that agreement says
nothing about the CADR. Each names what would confirm it.

| Entry | Confirmed by |
|---|---|
| `disk_controller` `power_on` | the disk controller schematic |
| `reset_condition` | the disk controller schematic |
| `transfer_memory_width` | the disk controller schematic (its Xbus address width) |
| `transfer_bad_start` | the controller and Trident drive documentation |
| `transfer_order` | the disk controller schematic |
