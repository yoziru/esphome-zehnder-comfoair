# Next-change durations

PDOs 81/82 are UINT32 seconds until the next fan or bypass change, `ff ff ff ff` means nothing is scheduled.

Next Fan Change In and Next Bypass Change In are timestamp sensors now, they show when the change happens and not a countdown text. The countdown changed on every poll so home assistant got a new value all the time. Now the time is only sent again when it moves more than 10 seconds, so a running timer is sent once and a new timer is sent right away. With no timer the sensor is empty and shows unknown in home assistant.

The timestamp needs the real time on the esp, so a `time` component has to be in the config. The normal configs already have one in `packages/common.yml`. If you only pick single packages add this

```yaml
time:
  - platform: homeassistant
```

Without a synced time the sensors just stay empty. The raw seconds are still in the internal `next_fan_change_in_raw` and `next_bypass_change_in_raw` sensors.

`make test` covers the sentinel, values above INT32_MAX and next to the sentinel, malformed frames, and that a running countdown is not published again.
