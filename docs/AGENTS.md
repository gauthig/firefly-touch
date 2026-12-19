# Specialist agents: what to type, and when

Two reviewers are built into this repository for anyone who opens it in
[Claude Code](https://code.claude.com/docs). They read the code, documents and screen images, then
tell you what they found. **They can't change anything.**

| Agent | Ask it about |
|---|---|
| `gui-ux-expert` | how a screen looks and reads, whether a guest could use it, warnings, button sizes, wording |
| `software-systems-architect` | reliability, memory, the bus, Bluetooth, security, tests, whether an idea fits the hardware |

## Commands

Open Claude Code in this folder and type one of these. Change the words in *italics*.

| Type this | What runs | When to use it |
|---|---|---|
| Run a specialist review of *the dump-valve controls* | both agents, and they question each other | a new feature, a redesign, anything that affects safety, before a release |
| Have the gui-ux-expert review *the bedroom climate screen* | UX only | a screen looks crowded or confusing, or before you approve a mockup |
| Ask the software-systems-architect *whether the gateway can also log to flash* | architect only | before building something, after a strange fault, when memory or the radio is tight |
| `@agent-gui-ux-expert` *your question* | UX only, always | you want to be certain which agent answers |
| `@agent-software-systems-architect` *your question* | architect only, always | as above |

Plain words are enough; there is no special syntax to remember.

**You don't need them for** a typo, a small fix, flashing a panel, or a question the documents already
answer. Just ask Claude. Each agent does its own reading, so a review with both uses noticeably more of
your Claude allowance than an ordinary question.

## More examples

**Screens**
- Have the gui-ux-expert walk through turning off every light from bed, at night.
- Have the gui-ux-expert compare the same reading on all three panels for wording and colour.
- Have the gui-ux-expert check that old or missing readings can't be mistaken for real ones.

**System**
- Ask the software-systems-architect what happens if the gateway restarts during a thermostat change.
- Ask the software-systems-architect which parts of the code have no automatic test.
- Ask the software-systems-architect to check the plan in issue 124 before we start.

**Both**
- Run a specialist review of the power screens, with one combined list, most important first.
- Run a specialist review of my idea to add *a generator start button*. Is it safe, and is it worth it?

## Getting a better answer

- **Name one thing**: a screen, a task or a question. "Review everything" gives a long, shallow list.
- **Say what bothers you**, if something does.
- **Say what you want back**, such as "the top five only" or "no code, just the idea".

## What you get back

Findings with the most serious first. Each says whether it is **proven**, **likely**, a matter of
**taste** or a **new idea**, and points to the image or line of code. When the two agents still disagree,
you see both sides. Nothing changes until you say so. To go ahead, reply for example:

> Open issues for findings 1 and 3. Leave the rest.

They work from simulator images and code. They can't see glare, feel the touchscreen or test on the
coach.

## If something goes wrong

| Problem | Do this |
|---|---|
| "Agent type not found" | Pull the latest `main`, open Claude Code in this folder and start a new session |
| You edited an agent and nothing changed | Wait a few minutes, or start a new session |
| The report says the agents could not message each other | The review is still valid: Claude passed the findings between them. See [direct messages](SPECIALIST-REVIEWS.md#how-the-agents-talk-to-each-other) |

The rules they follow are in [SPECIALIST-REVIEWS.md](SPECIALIST-REVIEWS.md). Their definitions are
[gui-ux-expert.md](../.claude/agents/gui-ux-expert.md) and
[software-systems-architect.md](../.claude/agents/software-systems-architect.md).
