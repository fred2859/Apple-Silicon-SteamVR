# Offline SteamVR tools

This guide applies to the timing, settings, and lifecycle tools under `tools/`.
Use offline checks only. The Mac runtime is maintained separately.

1. For each milestone, verify the checkout and preserve existing work. Run the
   relevant suites separately from their tool directories with
   `python3 -B -m unittest -v`. See [usage and inputs](README.md).
2. Review the diff for scope and secrets. Commit only the tested source, tests,
   and concise usage notes. Keep private conversations, handoffs, local paths
   and logs, credentials, binaries, and proprietary source and assets out of
   publication.
3. Push to a dedicated feature branch and open or update a pull request against
   `main`. Verify the remote commit SHA and report it with links and test
   results. Leave merging and visibility changes to the repository owner.
   Never force-push.
4. If publication is blocked, preserve the local commit and provide a patch
   with the exact blocker.
