# What Mole asks the network for

Mole sends nothing anywhere on its own except the two requests below. Network drives you configure yourself are, of course, a different matter.

## Checking for new versions

Mole is in no distribution's archive, so nothing updates it for you and nothing would
otherwise ever mention that a new version exists. **So when it starts, Mole asks once
whether it is out of date.** That is on by default, and **Help → Check for new
versions** turns it off.

What leaves your machine is one `GET` of one file:

```
https://raw.githubusercontent.com/Ogefest/mole/main/latest.json
```

carrying these headers and nothing else:

```
Host: raw.githubusercontent.com
User-Agent: Mole
Accept-Language: en
If-None-Match: "<the tag GitHub gave for that file last time>"
Connection: Keep-Alive
Accept-Encoding: <whatever compression your Qt offers>
```

**No install id, no counter, no platform, and no version number.** Two of those
headers are set by Mole rather than left to Qt, and both for this reason. The user
agent says `Mole` and no more: a version there would be a count of installs per
release arriving at somebody else's server. And `Accept-Language` is fixed at `en`
because Qt builds that header out of your system locale — a default request would say
`pl-PL,en,*` on a Polish machine, which is the one thing in it that says anything
about who is asking. `If-None-Match` is GitHub's own tag for the file from the last
time it was read, which is what makes the ordinary answer `304 Not Modified` with no
body at all. GitHub sees what it sees for any download from the repository, an
address and a time; Mole tells it nothing beyond that.

**Nothing is downloaded and nothing is installed, ever.** Mole names the version and
offers to open its release page. Updating is whatever you did to install it.

**You are told once per version, and then there is a week of quiet.** If a notice is
shown and you do nothing, Mole does not ask again — not even the question — for seven
days, and a version you have already been told about is never announced a second
time.

**Failure is silent.** No network, a captive portal, a proxy, a firewall, a server
error, an answer that stops half way: none of them produces a message, a line in the
session log above debug level, or a delay you would notice. A machine that cannot
reach GitHub behaves exactly like one that is up to date. `MOLE_LOG=update mole` says
what happened, if you want to know.

## Models for reading images

A scan can read the text in images and describe what they show, and both need a
model Mole does not ship. **Nothing about it touches the network until you open the
dialog that offers it**, and then only this:

```
https://raw.githubusercontent.com/Ogefest/mole/main/models.json
```

one conditional `GET` of the list of models, with the same headers as the version
check above — `User-Agent: Mole`, `Accept-Language: en`, and `If-None-Match` with
GitHub's tag for the copy already kept — and nothing else. The list is kept beside
the models, so with no network the dialog shows the last one and says how old it is.

**A model is downloaded only when you press Download**, after the dialog has shown
its size and its licence; ticking a box downloads nothing. Its files come from the
addresses the list names, Hugging Face at a pinned commit, and each one is checked
against the SHA-256 the list gives before it is installed, so a file that has been
changed is thrown away rather than used. The list lives in this repository, so a
model that moves is a commit rather than a new release
([ADR-0110](adr/0110-models-are-named-by-a-manifest-on-main.md)).

**Once a model is installed, nothing about scanning or searching uses the network.**
The indexes tab lists the installed models with their size and removes them.
`MOLE_LOG=model mole` says what the list held and what every download did.
