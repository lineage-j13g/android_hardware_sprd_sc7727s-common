# `libsprd_agps_agent`: between `gpsd` and the modem

`gpsd` asks for this library by name and uses one function of it:

```
const AgpsInterface* get_agps_cp_interface();
```

The structures are in `gps/agps/agent.cpp`. `init()` gives 0, -1 if there is no modem, or -2 if the callbacks do not fit.

The modem speaks AT commands on `/dev/stty_w21`. Commands end with a carriage return and are answered with `OK` or an error within 5 seconds.

| To the modem | |
|---|---|
| `AT+SPAGPSUL=type,state,priority,size,"hex"` | data for the network. A type other than 0 ends the session |
| `AT+CMTLRA=handle, answer` | the user allows a request for the position, or not |

| From the modem | |
|---|---|
| `+SPAGPSDL: type,state,priority,size,"hex"` | data from the network |
| `+SPAGPSEND` | the session ends |
| `+SPAGPSSTATE: state` | state of the radio connection |
| `+SPAGPSNILR` | the network wants the position |
| `+SPAGPSMTLR: handle,kind,notify,client size,coding,"hex",requestor size,coding,"hex"` | somebody asks for the position |
| `+SPAGPSRESET: type` | forget help data |

Android on Linux 4.19 has no modem yet. Then `init()` fails and `gpsd` goes on without. `tests/gps/agent.py` checks all of the above against the closed library on a pseudo terminal: all the same. It was never tried with a real modem.
