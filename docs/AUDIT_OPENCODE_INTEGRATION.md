# OpenCode integration audit (Qute)

Method: code inspection of src/core + src/overlay, the V2 API reference (opencode.ai/v2/docs, v2.opencode.ai/api-reference), the existing test suite, and new tests.
**No real opencode server was available** (no binary, network blocked from the sandbox): everything marked "Implemented/Improved/Newly Added" was verified against the in-process mock server and Qt tests, not against live opencode. Qt 6.4 was the only Qt available (project needs 6.5), so the overlay executable itself was NOT built or run; core + the new QML card were.

## Findings that changed the plan
1. **Questions exist in V2** (docs/OPENCODE.md said they were gone). Events `question.asked|replied|rejected`, reply/reject routes. Qute ignored them completely, so the agent blocked with no way to answer.
2. **Form cancel used the wrong route** (`DELETE …/form/{id}`; the reference documents `POST …/cancel`). Now POST first, DELETE as fallback.
3. **Permission reply body**: reference documents `{"reply":…}`; Qute sent `{"decision":…}`. Now `reply` first, `decision` on 400.
4. Forms could only be cancelled ("answer it in opencode, or cancel"); fields were never rendered.
5. Pending requests were lost on reconnect/session switch (events only); the sprite also left "waiting" after the first of several answers.

## Status per feature
| Area | Status | Notes |
|---|---|---|
| A Questions (single/multi, typed, descriptions, many per request, navigation, drafts, submit/dismiss, errors) | Newly Added | tst_interaction (wire + logic), QML card test |
| B Permissions (once/always/reject, action, resources, metadata, sub-agent sessions, queue) | Improved | reply body/route fixed; answered in the card; never auto-approved. Body dialect unconfirmed live |
| C Session status/lifecycle | Implemented (existing) / Not Verified | idle/busy/retry/error/done map to the sprite via AgentState; interrupt = abort(); session switch/restore exist. No session delete. Not re-tested by me beyond existing suites |
| D Tool activity | Implemented (existing) | running/finished/error tool cards, concurrent tools tracked in AgentState. Not re-verified |
| E Streaming/usage | Partial (existing) | text streaming, retry, compaction rows exist; token usage/context ring per roadmap; reasoning not exposed (left unexposed on purpose) |
| F Session management | Partial | select/new/switch/agent+model selectors exist; no delete; no metadata/parent-child browsing |
| G Subagents | Partial → Improved | child sessions' events/permissions are routed; questions/forms/permissions from a sub-agent now show a "sub-agent" tag and are answered in the child session. No subagent status list or navigation to child sessions |
| H Todo | Missing | no todo events handled (`todo.updated` not consumed) |
| I Forms | Newly Added | all field types, `when`, validation, server error display, URL mode shows link + cancel only (reply to a URL form not documented → Not Verified) |
| J MCP & Skills | Missing | status not surfaced (slash list shows skills/commands via catalog only) |
| K Git/worktree | Missing | nothing exposed |
| L PTY | Missing | nothing exposed; not added (no existing infrastructure, scope) |

## Files
New: src/core/interactionstate.{h,cpp}, src/overlay/InteractionCard.qml, tests/tst_interaction.cpp, tests/qml/tst_interaction_card.qml, this file.
Changed: src/core/opencodeclient.{h,cpp} (event normalisation, error parsing, reply/answer/cancel API with dialect fallback, interactionResult, injectEvent, interactionSessions), src/core/agentstate.{h,cpp} (pending queue, question/form events, reset on session switch), src/core/conversationmodel.cpp (question rows + answers), src/overlay/Main.qml (card, status bar), ConversationView.qml, main.cpp, CMake files, tests/tst_composer_ui.cpp, docs/OPENCODE.md.

## Tests run (Qt 6.4 shim, offscreen)
- 18 existing C++ test binaries: all pass. New tst_interaction: 31 pass (wire: reply bodies/paths, 400/404/409 handling, dialect fallback, DELETE fallback, recovery from lists, stale-card removal, malformed list never removes, session switch + return, sub-agent session reply, foreign-session events ignored, interrupt clears). Mutation check: reverting two fixes made 3 tests fail.
- QML card test (4 tests) pass with the real InteractionState.
- tst_composer (existing) fails to load here only because Composer.qml needs Qt 6.5+/Dialogs features; unrelated to this change.

## Remaining limitations / to verify on a real machine
Build with Qt ≥ 6.5 and run the overlay; try a real question (opencode "question" tool), permission and form against opencode V2; confirm the `reply` body, list route `/api/permission/request`, `.v2.` event names and URL-form behaviour. Minimise/restore and visual polish of the card were not exercised. Todo, MCP/skills, git/worktree, PTY, session delete, subagent navigation remain unimplemented.
