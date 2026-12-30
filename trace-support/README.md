# Trace source clocks

Revision 25 adds `init_always` to `debug_during_sleep`: bits that a session has to set also
when nobody asked for memory during sleep, because the port of a sleeping core does not
answer without them. The first chips with it are the STM32G47x/G48x. A consumer that does
not know the list ignores it, and loses the session when such a chip sleeps for long.

Revisions 20 to 23 add three things and move one.

- `boards` names a board whose way to its cores cannot be read from the wires, with
  the `links` to search and the only addresses of the `bus` that answer. `history`
  of a board gives the places of its trace encoder and its memory. The first two are
  the two FPGA designs of the AMD SCU35.
- `hides_core` in `debug_during_sleep` marks a chip whose core cannot be read at all
  while it sleeps, until the bits in `init` are set. `idcode_port` and `port` name
  the port for an address. `may_be_missing` marks a bit that not each chip of the row
  has. `hangs_during_sleep` lists addresses that must not be read through the port of
  a sleeping core, because the port does not come back before a reset. `read_through`
  names another port for them.
- The steps of the STM32H72x/H73x row for its debug block go through AP2 at `0xE00Exxxx`
  now, and those for GPIOB through AP1, because the port of the core cannot reach them
  while the core sleeps.

A consumer has to read the clock registers through the `port` that `src-clock` names, and not
through the port of the step. Without this the H72x/H73x row does not work from revision 22 on.
The ViewAlyzer app has revision 16 and uses the port of the step, so it needs this change
together with the newer catalog.

Revision 19 adds things that older consumers can ignore. `history` names, for
each core of a chip, the clocks, the input of the funnel and the memory for the
record of its instructions (ETM). `only_for` marks a step that is needed for a record
in RAM only. `no_effect` marks a step that writes to a part that the chip does not have
or to a word that is read-only, with the proof. A consumer that checks its writes leaves
such a step out. The steps of `stm32h5` go through AP0 now, because AP1 reads the
DBGMCU words as zero while the core sleeps (measured on an STM32H503).
In BKPT-Toolkit this file is called `target-catalog.json`.

Revision 18 adds two things that older consumers can ignore. `debug_during_sleep`
names, for each chip, the bits that keep its memories readable for a debugger while
the program sleeps. Only chips with a measurement have an entry: without these bits
they answer such reads with wrong bytes and no error. The `rom` match of a trace
row names the designer of the chip, because two vendors can use the same number and
the same address. There is one new trace row, `stm32g5`
(device ID `0x44A` at `0x44026000`, trace pins through `0x44026004`). It comes from
ST's device header and is not measured yet, and it is the last row, so other chips are
not asked for its address first.

Revision 17 adds the STM32H72x/H73x debug profile (ROM part `0x483`, M7 on
AP0) and read-only guards for its clock-gated D1 debug ROM and SWO on AP2.
Discovery defers them when their clock bits are clear or unreadable. A confirmed
M7 identity permits the existing SYSRESETREQ policy even when optional trace
discovery is deferred. It does not turn on clocks or weaken reset verification.

Revision 15 adds `debug_profiles`, independently versioned at schema 1. Its
shape is defined by `debug-profiles.schema.json`. These profiles describe core
access paths and identity requirements; they do not configure CTI or write
device registers. The ordered `devices` trace rows are unchanged.

The STM32H7x5/x7 profile requires both the M7 on AP0 and M4 on AP3 before it
is confirmed. The ROM family part `0x450` also occurs on single-core H7 parts,
so a family-only match remains a suggestion. A missing core must not be
fabricated from the catalog. Multiple matching profiles are ambiguous.
Consumers without debug-profile support continue to use the trace rows;
installing this data alone does not enable multicore debugging.

Revision 14 routes the STM32C562 trace gate through system AP0, matched by device ID `0x44E` at
`0x44024000`. It enables DBGMCU trace clocks, the SWO pin and debug during
stop/standby through `0x44024004`, then uses the standard Cortex-M TPIU.
The C562 core is on AP1, which returns zero for these vendor registers while
the core sleeps. Both the match and initialization therefore declare AP0.
This corrects the revision 13 route, which worked with a halted core.
This route has been exercised with the rack's NUCLEO-C562RE at 144 MHz core
and 2 MHz SWO. Other C5 device IDs are not implicitly enrolled.

`src-clock-div` on a `$prescaler` operation specifies a fixed integer
core-to-trace divider. The target prescaler is
`max(1, floor((cpu_hz / divider) / swo_hz)) - 1`.

Revision 12 introduces `src-clock` for the H723 RCC clock tree:

```json
{
  "kind": "stm32h7-rcc",
  "cfgr": "0x58024410",
  "d1cfgr": "0x58024418",
  "pllcfgr": "0x5802442C",
  "pll1divr": "0x58024430"
}
```

This object replaces `src-clock-div` on the H723 SWO CODR operation.
The interpreter reads RCC_CFGR.SWS and RCC_D1CFGR.D1CPRE. For HSI, CSI
or HSE, traceclkin uses the system source before D1CPRE, so
`trace_hz = cpu_hz * core_prescaler`.
When SWS selects PLL1, the core branch uses PLL1 P and trace uses PLL1 R:
`trace_hz = cpu_hz * core_prescaler * (DIVP1 + 1) / (DIVR1 + 1)`.
Here DIVP1 and DIVR1 are the encoded register fields; the core prescaler
uses the RCC D1CPRE lookup table. PLL1 R must be enabled.

The interpreter does not change RCC. Unsupported models, unreadable
registers, reserved sources and a disabled PLL1 R output are errors,
not permission to substitute a fixed ratio. Resolve clocks before vendor
writes, and use the same source for target and receiver-rate calculations.

See [ST AN5419 Figure 16](https://www.st.com/resource/en/application_note/dm00663674.pdf)
and RM0468 RCC register definitions. Native C and Rust consumers contain
matching oscillator, PLL, core-prescaler and failure regression cases.

Ship this catalog with a consumer that implements the model. Older
interpreters may ignore unknown JSON properties; replacing only their
catalog does not upgrade their clock handling. The legacy C++ app's
snapshot remains separate pending support in its interpreter.
