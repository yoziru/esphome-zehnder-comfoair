# Optional active error reporting

Include `packages/active_errors.yml` alongside the normal base/dashboard package.
The unit's active errors are read with RMI `GETACTIVEERRORS` (`80 03 01`) and exposed as:

- **Active Errors** (text sensor): `No active errors`, or each active error as
  `<id>: <description>`, separated by `; `.
- **Active Error IDs** (text sensor): the same errors by number only, for example `25,27,41,43,49`,
  or `none`. It stays short when several errors are active and is the same in every language.
- **Has Active Errors** (binary sensor, `problem` device class): on while any error is active.
- **Reset All Errors** (button, diagnostic): sends RMI `RESETALLERRORS` (`82 03 01`) and, if
  the unit answers, reads the active errors straight back so the entities above update
  at once. It does nothing on boot and only acts when pressed.

## Including the package

ESPHome Device Builder (remote package): list it next to your board's dashboard file.

```yaml
packages:
  yoziru.esphome-zehnder-comfoair:
    url: https://github.com/yoziru/esphome-zehnder-comfoair.git
    ref: ${zehnder_comfoair_ref}
    files:
      - zehnder-comfoair-q-m5stack-atoms3.dashboard.yml
      - packages/active_errors.yml
```

Local checkout (CLI): add it next to the base and board packages in your device file.

```yaml
packages:
  base: !include packages/base.yml
  device_base: !include boards/m5stack-atoms3.yml
  active_errors: !include packages/active_errors.yml
```

**Warnings count.** Has Active Errors is on for every active entry, including the status and
warning flags the unit raises as well as faults, for example the filter warnings (77–79), service
mode (80), bypass in manual mode (89), hood active (96) and the status flags 97 and 100. This is
deliberate: a filter change that is due keeps the sensor on as a reminder. To react to only some of
them, match the ID at the start of an entry (for example `79:`) in an automation or template sensor.

ID 100 ("Error analysis is in progress…") is transient: the unit raises it
while it checks its errors, after **Reset All Errors** and at power-up until its initialisation is
complete, so Has Active Errors can be on briefly then. A reset does not clear warnings that describe
a condition, such as the filter flag; those stay on until the condition is gone, for example after the
filters are changed.

## Using the errors in Home Assistant

Several errors can be active at once. **Active Errors** is for reading: one string with the entries in
ID order, separated by `; `, and cut off with `...` when it is too long for Home Assistant (five faults
can be enough). **Active Error IDs** is for automations and template sensors: the same errors as
numbers, separated by `,`.

For example, these template sensors go in your Home Assistant configuration (not on the ESPHome
device). Replace the entity ID with yours:

```yaml
template:
  - binary_sensor:
      # On while a filter change is due or about to be (IDs 79 and 77)
      - name: "MVHR filter change due"
        unique_id: mvhr_filter_change_due
        device_class: problem
        availability: "{{ states('sensor.zehnder_comfoair_q_active_error_ids') not in ['unknown', 'unavailable'] }}"
        state: >
          {{ states('sensor.zehnder_comfoair_q_active_error_ids').split(',') | select('in', ['77', '79']) | list | count > 0 }}

      # On only for real faults, ignoring the status and warning flags
      - name: "MVHR fault"
        unique_id: mvhr_fault
        device_class: problem
        availability: "{{ states('sensor.zehnder_comfoair_q_active_error_ids') not in ['unknown', 'unavailable'] }}"
        state: >
          {% set ignore = ['none', '77', '78', '79', '80', '89', '96', '97', '100'] %}
          {{ states('sensor.zehnder_comfoair_q_active_error_ids').split(',') | reject('in', ignore) | list | count > 0 }}

  - sensor:
      # How many errors and warnings are active
      - name: "MVHR active error count"
        unique_id: mvhr_active_error_count
        availability: "{{ states('sensor.zehnder_comfoair_q_active_error_ids') not in ['unknown', 'unavailable'] }}"
        state: >
          {{ states('sensor.zehnder_comfoair_q_active_error_ids').split(',') | select('match', '[0-9]+$') | list | count }}
```

The `availability` lines keep these sensors unavailable, and not wrongly off, while the device is
offline. The "fault" example treats an ID with no description (`Unknown error`) as a fault, and the IDs
it ignores are the status and warning flags listed above (97 is a status flag according to Zehnder's
manual). A list of IDs long enough to exceed 255 characters ends in `,...` after the last whole ID.

## Polling

`error_poll_interval` sets how often the errors are read. The default is `5min`, with the first
read 15 s after boot. Override it in your device YAML, on the same component the package extends:

```yaml
zehnder_comfoair_q:
  error_poll_interval: 15min
```

**`error_poll_interval: never` disables polling.** The entities are still created, but the errors
are never read periodically, so the error entities only update when a read is triggered: after
pressing **Reset All Errors**, or from your own YAML, for example
`lambda: id(comfoair)->request_active_errors();`. To remove the feature
completely, leave `packages/active_errors.yml` out: there are then no entities and no polling, and
the code, the RMI layer and the description text are not compiled into the firmware.

The read is a single GET command and changes no setting.

## Wording

Descriptions are the ERRORS table (firmware 1.4.0+ numbering) of
[aiocomfoconnect](https://github.com/michaelarnauts/aiocomfoconnect) (`aiocomfoconnect/const.py`), used
as written. They say which part failed, for example `The extract air fan has a malfunction (FAN_EHA ERROR)`,
and some end with the code aiocomfoconnect uses for it. An ID with no description shows as
`Unknown error`.

Zehnder's ComfoConnect PRO Modbus installation manual (revision 137), section 9.5 "ComfoAirQ alarm
codes" (Table 2), lists the same IDs and was used to cross-check them. It words many of them
differently: it names sensors by designation (T11, P12, F12, ...) and in places gives a different
meaning, for example ID 80 is "Service mode is active" here and "Standby is active" in the manual. The
manual has no entry for IDs 63–65, 70–73 and 82–88, which rely on aiocomfoconnect alone.

Home Assistant rejects entity states longer than 255 characters, so a long list of descriptions is
shortened with `...`. The full text is logged at debug level, and **Active Error IDs** still lists
every ID.

## Language

English is the default. The language is a **compile-time** choice for devices with little
memory: `error_language: <code>` on the `zehnder_comfoair_q:` block selects one
`error_descriptions_<code>.h` and only that file is compiled into the firmware. Other language
files in the component folder are ignored, so they cost no flash or RAM, and the text is
constant data held in flash. An unknown code is rejected when the config is validated.

To add a language, copy `components/zehnder_comfoair_q/error_descriptions_en.h` to
`error_descriptions_<code>.h` in the same folder (it must stay flat beside the other component
files, as ESPHome's local component copy does not include subfolders), translate the strings, keep
the `#ifdef` wrapper, and set `error_language: <code>`. No C++ changes are needed. Translate the two
strings for "no active errors" and "unknown error" as well as the entries, keep the IDs unchanged,
save the file as UTF-8 and do not use `; ` inside a description, as it separates the entries.

## Protocol

Requests go through a small queued request/response layer (`send_rmi_request`): requests
are sent one at a time, multi-frame responses (up to 7 data bytes per frame, last frame
flagged `0x80`) are reassembled in order, and a missing or out-of-order response, a
protocol error response, or a 2 s timeout ends the request without publishing. Responses
from the unit (`0x1F` prefix, request bit clear) are routed in by the CAN frame trigger in
the package, and only those sent by `unit_node_id` (default 1) to `local_node_id` are used; responses are not correlated by RMI sequence number. Bit *n* of the response
(least significant bit first) is error ID *n*.

At `DEBUG` log level each request and each reply frame is logged, followed by the decoded list.
