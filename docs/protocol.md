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
```

- `state`: calibrating, armed, capturing, reported, fault
- `kind`: drop, knock, tip
- `mg`: total acceleration per sample, 400 values, oldest first
- `status` every second and in reply to a `status` command
- `window` after the event, once the 400 samples are captured
- every command gets an `ack`, with `ok` false if it was invalid

## Laptop to board

```
{"cmd":"arm"}
{"cmd":"reset"}
{"cmd":"set","param":"impact_mg","value":2500}
{"cmd":"status"}
```

`param`: `freefall_mg`, `impact_mg`, `tilt_deg`.

## Rules

- The board never waits for the laptop.
- The laptop retries the serial port every second after an unplug and sends
  `status` on reconnect.
