# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file. 

2026-12-06

[Rewritten. The new text applies and overrides the old one.]

1. Need a link to our Github repository in the publication references.

2. README.md needs to be cleaned. It is supposed to be a concise
introduction into the tool, and it should refers what each file and
directory is supposed to do. Now its bloated.

3. User manual: What kind of logs do we have and what kind of data can
we extract from them? Add pertinent options to the tool if needed.

4. Publication: Change the naming of plain -> vanilla. Explain what it contains.

5. There is an attempt at a T-suffix test in contrib. Expand it if
necessary to show the benefits of T-suffix.

[New]
6. Make the campaign log a first-class artifact.
The scaled experiment needed per-run records from several campaigns. The
`--log` file already has them, but a campaign that appends to an existing log
leaves two attempts in one file with no attempt marker; the first attempt and
the restart can only be separated by the run-number reset. Add a campaign id
or a session-start record to the log header, and let `report` select one
attempt. This would also make the combined log a supported input instead of
a concatenation.


