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
| `unassigned_low` | H19, the bus-address histogram |
| `beeper` | H11: the I/O board schematic for the value a read drives |
| `unassigned_114` | H19, the bus-address histogram |
| `unassigned_130` | H19, the bus-address histogram |
| `serial` | H19, the bus-address histogram |
| `unassigned_high` | H19, the bus-address histogram |
| `read_only_writes` | H11: the I/O board schematic |
| `memory` | H11 and H19, as cadr.json tv_memory |
| `sync_data` | H11: the TV sync schematic (sch ntvinc) |
| `tv` `power_on` | H11: the TV schematic; the frame buffer's power-on contents are random on real memory |
| `vertical_interrupt` | H11: the TV schematic for the flag's timing; lockstep compares the interrupt boundaries |
| `display` | H11: the TV schematic; a frame-dump comparison at the Listener |
| `obsolete_150` | H19, the bus-address histogram |
| `obsolete_154` | H19, the bus-address histogram |
| `chaos_interrupt` | H11: the Chaosnet interface's bus request logic |

These `profiles/100/cadr.json` entries have the same status.

| Entry | Confirmed by |
|---|---|
| `conditional_alu` `decode` | schematic sheet 3D04, the decoder of the multiply and divide steps |
| `conditional_alu` `carry` | the ALUC4 schematic sheet |
| `conditional_alu` `divide_bits_6_and_5` | the ALUC4 schematic sheet |
| `bus_access` `unclaimed_unibus` | H11 for the value read; H19, the bus-address histogram |
| `unibus_addresses` `tape_controller` | H19, the bus-address histogram |
| `xbus_io_devices` `tv_memory` | H11 and H19: the TV schematic and the bus-address histogram |
| `xbus_io_devices` `color_tv_memory`, `color_tv_control` | H19, the bus-address histogram with the color TV off |
| `xbus_io_devices` `tv_control` | H11: the TV schematic |
| `xbus_io_devices` `prom_parity_fix_word` | H19; the bus interface schematic for the value read |
| `reset_and_boot` `reset_fault_flag` | H9b: the comparison at the PROM's exit |
