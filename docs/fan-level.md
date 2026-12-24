# Fan level

Setting the fan level (Fan Speed select, fan on/off and speed) used to send the level timer with the preset duration. The unit then treats it as a temporary override, so after the timer ran out it went back to its schedule. Turning the fan off in home assistant set Away and some time later the fan came back on by itself.

The level is now sent with a permanent timer (`ff ff ff ff`) like Away mode and the temperature profile already do. It stays until you pick another level. Turning Auto Ventilation on still cancels it (`85 15 01 01`) and the unit goes back to its schedule.

`make test` checks that a selected level is sent with the permanent duration.
