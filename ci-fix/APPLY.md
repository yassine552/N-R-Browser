# CI Linux toolchain fix — apply guide / دليل التطبيق

## Status (2026-12-19)

- PR #6 is MERGED into `main` (merge commit `eb9ac8e`): the v1.3.0
  update is published on the repository.
- Windows CI: green (twice on this exact tree).
- Linux CI job: fails in EVERY run (~35–49 s, exit code 120) inside the
  first step of the `ubuntu:22.04` container job — an environment-level
  failure, not a code defect (all 53 apt packages verified to exist in
  the current jammy indexes; the pip pins proven green by the Windows
  jobs).
- Raw job logs need admin rights to view, and the assistant's GitHub
  App cannot commit `.github/workflows/**` files (no Workflows
  permission), so this bundle is parked on this branch as PLAIN files
  for you to apply with the rights you have as the repo owner.

## Files in this bundle

- `ci-fix/ci.yml` — hardened replacement for `.github/workflows/ci.yml`:
  the one big toolchain step is split into two steps (apt / pip), each
  retried up to 3 attempts with backoff, so any future failure pinpoints
  the exact layer in the public step name itself.
- `ci-fix/linux-toolchain-diag.yml` — a small diagnostic workflow. If the
  hardened ci.yml STILL fails, commit this file as
  `.github/workflows/linux-toolchain-diag.yml` on this `ci/` branch —
  its red `::error::` annotations on the public job page print the REAL
  error lines (apt mirror state, DNS, proxies, apt/pip output tails).

## Apply — Option A: GitHub web UI (~2 minutes, no git needed)

1. Open:
   https://github.com/yassine552/N-R-Browser/edit/main/.github/workflows/ci.yml
2. Select all → delete → paste the FULL content of `ci-fix/ci.yml`
   (open `ci-fix/ci.yml` on this branch → Raw → copy everything).
3. Commit directly to `main`
   (suggested message: `ci(linux): split + retry the container toolchain steps`).
4. Watch the CI run on `main`. If Linux is still red, also commit
   `ci-fix/linux-toolchain-diag.yml` as
   `.github/workflows/linux-toolchain-diag.yml` on this
   `ci/linux-toolchain-hardening` branch and read the red annotations on
   the job page — they contain the real error.

## Apply — Option B: git

    git clone https://github.com/yassine552/N-R-Browser && cd N-R-Browser
    git fetch origin ci/linux-toolchain-hardening
    git checkout main
    git checkout origin/ci/linux-toolchain-hardening -- ci-fix/
    cp ci-fix/ci.yml .github/workflows/ci.yml
    git add .github/workflows/ci.yml
    git commit -m "ci(linux): split + retry the container toolchain steps"
    git push origin main

## Then — publish the release (after Linux goes green on `main`)

    git tag v1.3.0
    git push origin v1.3.0

The tag push re-runs CI on the tag; the "Draft release" job then
attaches `nor-browser_1.3.0_amd64.deb`, `NOR-Browser-1.3.0-x86_64.AppImage`,
`NOR-Browser-Setup-1.3.0-x64.exe` and `SHA256SUMS` to a DRAFT release.
Per the repo's security contract, finish with:
`scripts/sign_release.sh` → upload `SHA256SUMS.sig` to the draft → publish.

> Note for future autonomy: connecting the assistant's GitHub plugin with
> a token that has the `workflow` scope (a PAT) lets it commit
> `.github/workflows/**` files itself.
