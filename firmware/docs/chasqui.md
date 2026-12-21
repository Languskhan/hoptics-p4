# Hoptics Chasqui v2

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
| `^L <name>\|<name>\|...` | the command post names the status buttons: 7 slots (OK, MOVE, RALLY, OUT, S1, S2, S3), up to 10 characters each, empty keeps the word |
| `^Q <KEY> <lat>,<lon>\|- [text]` | v2: a quick report, one tap, with the position (`-` if none). `KEY` is 1–8 of `A-Z 0-9`, the text is the button's words |
| `^U <first>/<total> KEY=text\|...` | v2: the command post sets the team's quick reports (1–8), in parts that each fit in a message |
| `^K <ACK\|ENRT\|HEARD> <name>` | v2: about a teammate. `ACK` the command post has their call for help, `ENRT` the sender is on the way to them, `HEARD` the command post hears a new runner |
| `^R <seq> <name>,<name>,...` | v2: the same roll call again, for the runners named only |

- `ST` is one of: `OK`, `MOVE`, `RALLY`, `HELP`, `OUT`, `S1`, `S2`, `S3` (S1–S3 are the team's extra buttons, once named with `^L`)
- `^L` and `^U` are set by the command post that created the team. It ignores them from anyone else; a console that joined, and every handheld, takes the latest.
  - A name is 0–10 characters of printable ASCII, with no `|` and no space at either end. `S1`–`S3` are offered only once named.
  - Only the name shown changes; the word sent stays the token (`^S S1`), so every radio agrees.
  - As with every line, anyone with the team code could send one.
- `KIND` is one of: `RALLY`, `HAZ`, `WATER`, `MED`, `CP`, `NOTE`
- `REPORT` is one of: `SPOT`, `WELFARE`, `NEED`
- Coordinates are decimal degrees with up to 5 decimals (about 1 m): no exponents and no spaces.
- A note can be up to 47 bytes, a label up to 24, and a report up to 79. Control characters become spaces.
- Anything that doesn't match exactly is shown as ordinary chat.
- **Mixed versions:** a radio on v1 (Hoptics-MC before 0.3.5, the console before 0.5.2) shows the v2 lines as plain chat and keeps working with the rest.
- **Default quick reports** (until the command post sets its own): `HERE` I'm here, `CP` At checkpoint, `WATER` Need water, `MED` Need medic, `HAZ` Hazard here, `CLEAR` All clear, `LATE` Running late, `RTB` Heading back.

## Airtime rules
- **Almost nothing is sent automatically:** only the lines listed below, and the beacon if you switch it on. The beacon sends at most every 5, 10 or 15 minutes, and waits twice as long while the channel is more than 25 % busy.
- **Gaps between messages:**
  - the console's chat limits (1 s apart, 10 a minute)
  - at least 3 s between Chasqui messages
  - one roll call a minute
  - a manual position share at most every 20 s
  - asking a roll call again at most every 30 s
- **What the console sends by itself (v2):** `^K HEARD` once for each new runner, and with it the team's status names and quick reports if you set your own (only the console that created the team, 10 minutes apart at most). The status names also go out after each roll call. These lines go one by one, 10 s apart, so your own taps (NEED HELP above all) never wait behind them.
- **What a handheld can send by itself (v2):** NEED HELP again every 30 s, three times at most, until someone answers it (`^K`); a roll-call answer after a minute, only if its owner switched that on; the smart beacon (after moving 150 m, at most once a minute, else every 15 minutes) if chosen.

## On the console
- **Chasqui page:** your status, NEED HELP, the runners (status, age, hops, distance and roll-call answers), actions, markers and the ops log.
- **Setup** (Actions > Setup): the team's names for the status buttons and its quick reports, sent to the team. Only on the console that created the team. When any of S1–S3 is named, the status buttons go into two rows of four.
- **Roles:** hold a runner's row to give them a role (Lead, Medic, Sweep, Driver). Roles stay on this console.
- **A call for help:** the banner shows who is on the way, the nearest teammate and the nearest medic, and **Answer** tells the runner that you have their call (`^K ACK`).
- **Roll call:** the count of answers shows by the button, and **Ask again** asks only those who haven't answered.
- **More than one command post** (another console, or Hoptics Scope): the latest roll call, whoever sent it, is the one the answers count against, and the next one goes on from its number. A post that has sent a roll call isn't counted as a runner, asked again or told that it's heard.
- **Quick reports:** in the ops log and as pins on the Map (Need medic plays the alert tone).
- **Web dashboard** (signed in, over HTTPS): the **Chasqui team** card shows the same picture and can do what the Chasqui page does, except create, join or leave a team or show its code. `GET /api/chq` is a copy made on the console's UI task whenever something changes (names are escaped, and never the key); `POST /api/chq` (`{"op": "ack", "a": "Diego"}` and the like, with the `X-Hoptics` header) puts the action in a queue of six that the UI task runs with the touch screen's own checks.
- **Map:** runners show as dots in their status colour; markers show as tags.
- **NEED HELP:** a call from a runner raises a red banner, plays the alert tone and opens the Chasqui page.
- **Ops log:** each day's log is also written to `/sd/hoptics/chasqui/YYYYMMDD.log` (UTC, tab-separated).
- **Chat:** in the team channel, Chasqui lines read as words, for example `[Chasqui] Position 38.70120,-121.18050 · OK`.
