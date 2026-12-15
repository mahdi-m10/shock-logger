# Host protocol (draft v1)

JSON, one message per line, UART0 at 115200 baud. Agree changes here
before changing either side.

- The board ends lines with `\r\n`, like `printf`, so serial terminals show
  one message per line. Both sides accept `\n` or `\r\n`.
- Debug `printf` output shares UART0. It can appear between messages but
  never inside one: the host task writes each message in a single call.
- Both sides read a line from its first `{` and ignore lines without one
  (boot messages, debug text, noise left over from before a connection).

## Board to laptop

```
{"type":"status","state":"armed","uptime_ms":123456}
{"type":"event","kind":"drop","t_ms":123456,"peak_mg":4100}
{"type":"window","t_ms":123456,"rate_hz":200,"pre":200,"post":200,"mg":[1002,998,...]}
{"type":"ack","cmd":"set","ok":true}
{"type":"stats","uptime_ms":123456,"period_ms":5000,"overload":false,
 "tasks":[{"name":"sampling","cpu":3.2,"stack_free":1840},...],
 "sampling":{"period_min_us":4999,"period_max_us":5019,"wake_max_us":37,"work_max_us":1250,
             "overruns":0,"drops":0,"i2c_errors":0,
             "alarm_last_us":85,"alarm_max_us":240},
 "cmds":{"ok":3,"bad":1,"dropped":0}}
```

- `state`: calibrating, armed, capturing, reported, fault
- `kind`: drop, knock, tip
- `mg`: total acceleration per sample, 400 values, oldest first
- `status` every second and in reply to a `status` command
- `window` after the event, once the 400 samples are captured
- every command gets an `ack`, with `ok` false if it was invalid
- `stats` every 5 s, on one line (wrapped above to fit):
  - `tasks`: every FreeRTOS task. `cpu` is its share of one core over the
    last `period_ms`, in percent (the ESP32 has two cores, so all tasks add
    up to about 200). `stack_free` is the least free stack it has had since
    it started, in bytes
  - `sampling`: the sampling task's timing figures (`shared.h`). The
    period, wake and work figures are the extremes since the last `stats`
    line; `overruns`, `drops` and `i2c_errors` count since boot.
    `alarm_last_us` and `alarm_max_us` are the delay from detection
    deciding (the event is queued) to the LED turning on, for the last
    alarm and the worst one since boot. They stay 0 until the first alarm.
    The full impact-to-LED time also includes the sampling period (up to
    5 ms) and the sensor's filter delay
  - `cmds`: commands the host task passed on, rejected, or dropped because
    `cmdQ` was full

## Laptop to board

```
{"cmd":"arm"}
{"cmd":"reset"}
{"cmd":"set","param":"impact_mg","value":2500}
{"cmd":"status"}
{"cmd":"overload","value":1}
```

`param`: `freefall_mg`, `impact_mg`, `tilt_deg`.

`overload` starts (`value` 1) or stops (0) the overload test: busy tasks
at priority 1 on both cores. The host task handles it, not detection.

## Rules

- The board never waits for the laptop.
- The laptop retries the serial port every second after an unplug and sends
  `status` on reconnect.
