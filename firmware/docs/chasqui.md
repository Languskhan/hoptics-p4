# Hoptics Chasqui v1.1

How the team messages work. Chasqui runs over the mesh only: no internet, Wi-Fi or server is needed. It is named after the Inca relay runners, who passed messages hand to hand between waystations.

## Team channel
A team is a **private MeshCore channel**, encrypted with MeshCore's own channel encryption under a random 128-bit key.
- **Team code:** the key written as 26 Crockford base32 characters, shown as `XXXX-XXXX-XXXX-XXXX-XXXX-XXXX-XX`. When it is typed in, dashes and spaces are ignored, lower case is accepted, and O is read as 0 and I or L as 1.
- **Stock MeshCore apps:** add a private channel with the same name and the key in hex. Both are shown under **Code** on the console.
- **Who can send:** anyone with the code can read the team's messages and send as any name, since names are claims within the team. Share the code the way you would share a radio password.

## Messages
Each message is one line of plain text on the team channel. MeshCore adds the sender's name. Fields are separated by a single space, and every message starts with `^`:

| Message | Meaning |
|---|---|
| `^P <lat>,<lon> <ST>` | position and status |
| `^S <ST> [note]` | status only |
| `^H <lat>,<lon>\|- [note]` | needs help, with the position if known (`-` if not) |
| `^R <seq>` | roll call (from the command post), seq 1–999 |
| `^A <seq> <ST> [<lat>,<lon>]` | answer to roll call `seq` |
| `^M <id> <KIND> <lat>,<lon> [label]` | marker added or moved. `id` is 3 characters from `0-9 a-z`, unique among the sender's own markers |
| `^M <id> DEL` | the sender removes their marker |
| `^T <REPORT> <text>` | a short report |
| `^L <n>\|<n>\|<n>\|<n>\|<n>\|<n>\|<n>` | the team's names for the status buttons (from the command post) |

- `ST` is one of: `OK`, `MOVE`, `RALLY`, `HELP`, `OUT`, `S1`, `S2`, `S3`
- `^L` names the 7 status buttons other than HELP, in this order: `OK`, `MOVE`, `RALLY`, `OUT`, `S1`, `S2`, `S3`.
  - Each name is 0–10 characters of printable ASCII, with no `|` and no space at either end.
  - An empty name means the button keeps its usual word. `S1`–`S3` are offered only once named.
  - Only the name shown changes; the word sent stays the token (`^S S1`), so every radio agrees.
  - The console sets them. It ignores `^L` from anyone else, and sends them again 3 s after each roll call, so late
    joiners get them. As with every line, anyone with the team code could send one; runners take the latest.
- `KIND` is one of: `RALLY`, `HAZ`, `WATER`, `MED`, `CP`, `NOTE`
- `REPORT` is one of: `SPOT`, `WELFARE`, `NEED`
- Coordinates are decimal degrees with up to 5 decimals (about 1 m): no exponents and no spaces.
- A note can be up to 47 bytes, a label up to 24, and a report up to 79. Control characters become spaces.
- Anything that doesn't match exactly is shown as ordinary chat.

## Airtime rules
- **Nothing is sent automatically** unless you switch the beacon on. The beacon sends at most every 5, 10 or 15 minutes, and waits twice as long while the channel is more than 25 % busy.
- **Gaps between messages:**
  - the console's chat limits (1 s apart, 10 a minute)
  - at least 3 s between Chasqui messages
  - one roll call a minute
  - a manual position share at most every 20 s

## On the console
- **Status button names:** Chasqui > Code > **Status buttons**. Type up to 7 names and tap **Send to team**. When
  any of S1–S3 is named, the status buttons go into two rows of four.
- **Chasqui page:** your status, NEED HELP, the runners (status, age, hops, distance and roll-call answers), actions, markers and the ops log.
- **Map:** runners show as dots in their status colour; markers show as tags.
- **NEED HELP:** a call from a runner raises a red banner, plays the alert tone and opens the Chasqui page.
- **Ops log:** each day's log is also written to `/sd/hoptics/chasqui/YYYYMMDD.log` (UTC, tab-separated).
- **Chat:** in the team channel, Chasqui lines read as words, for example `[Chasqui] Position 38.70120,-121.18050 · OK`.
