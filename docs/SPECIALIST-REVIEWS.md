# Specialist reviews

Two permanent specialists for Claude Code are stored in this repository:

| Agent | Speaks for | Definition |
|---|---|---|
| `gui-ux-expert` | the untrained person using the panel | [gui-ux-expert.md](../.claude/agents/gui-ux-expert.md) |
| `software-systems-architect` | correctness, reliability and maintainability | [software-systems-architect.md](../.claude/agents/software-systems-architect.md) |

Both only read and propose. Neither outranks the other, and the owner decides.

## Asking for a review

In a Claude Code session in this repository, ask in plain words:

> Have the gui-ux-expert review the bedroom climate screen.

> Ask the software-systems-architect whether the gateway can also log to flash.

> Run a specialist review of the dump-valve controls.

"A specialist review" means both agents and the procedure below. You can also pick one with
`@agent-gui-ux-expert` or `@agent-software-systems-architect`.

## Procedure for the lead

The **lead** is the main Claude Code session. Start the agents only when the owner asks for them.

1. **Brief.** Give both the same scope, question and file list. Include images of the screens concerned.
   If one is missing, capture it with the simulator first; the agents can't run anything.
2. **Independent analysis.** Run both at the same time. Neither sees the other's work yet.
3. **Exchange.** Give each the other's full findings, unedited. Each answers every finding: agree,
   disagree with a reason, or propose an alternative.
4. **Second exchange**, only for points still in dispute. Then stop.
5. **Check.** Before reporting a serious finding, open the cited line or image and confirm it.
6. **Report** to the owner:
   - agreed recommendations, most important first, each with its evidence label, effort and test;
   - trade-offs, and who gave way on what;
   - **disagreements that remain**, with both positions in the agents' own terms. The lead may add a
     view of its own, marked as such, and must not present it as agreement;
   - what could not be checked without the coach.
7. **Wait for the owner's decision.** Approved work follows the normal process: issue, branch, checks,
   hardware confirmation, pull request.

### How the agents talk to each other

Both have the `SendMessage` tool, so they can write to each other directly. Tested both ways on
2026-12-19 in the desktop app (Claude Code 2.1.353).

- **They need each other's agent ID.** The role name (`software-systems-architect`) was not found as an
  address. The lead starts both agents, then, at step 3, gives each the other's ID. A message to an
  agent that has finished wakes it again, with its memory of the review.
- **Independent analysis still comes first.** The lead hands out the IDs only after both have reported.
- **The lead does not see their messages.** Each agent therefore lists in its report what it asked, what
  it was told and what changed its mind.
- **Stop after two exchanges** on the same point, and record the disagreement.
- If direct messages fail, the lead passes the findings on and says so in the report.

The test machine had Claude Code's experimental agent teams turned on
(`CLAUDE_CODE_EXPERIMENTAL_AGENT_TEAMS=1`, in the local `.claude/settings.local.json`, which is not
committed). Whether direct messages also work without it was not tested. Each person decides for
themselves whether to turn it on. Edits to an agent's definition can take a few minutes to load.

## Change control

Without the owner's explicit approval, neither agent nor the lead acting on their advice may change
application behaviour, delete or refactor source, install dependencies, change build settings, commit or
push. Review documents are written only when the owner asks for them, and by the lead.

The agents have no tool that can edit a file or run a command. They may message only each other and
the lead; that limit, like the next one, is an instruction and not a technical block. They are told not to open the local files
that hold keys and passwords.

## Keeping the agents current

The definitions name documents, not version numbers or open issues, so most changes need no edit here.
Update them when a document they name moves, a board or display changes, or one of the listed invariants
changes.
