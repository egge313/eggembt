# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file. 

2026-12-06

[Rewritten. The new text applies and overrides the old one.]

1. Make the campaign log a first-class artifact.
The scaled experiment needed per-run records from several campaigns. The
`--log` file already has them, but a campaign that appends to an existing log
leaves two attempts in one file with no attempt marker; the first attempt and
the restart can only be separated by the run-number reset. Add a campaign id
or a session-start record to the log header, and let `report` select one
attempt. This would also make the combined log a supported input instead of
a concatenation.

2. Do the rest of your latest suggestions in TODO-suggestions-by-AI.md.
