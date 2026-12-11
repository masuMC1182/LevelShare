#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
command -v gh >/dev/null || { echo 'Install: pkg install git gh'; exit 1; }
gh auth status >/dev/null 2>&1 || gh auth login --hostname github.com --git-protocol https --web
gh auth setup-git
if ! git rev-parse --is-inside-work-tree >/dev/null 2>&1; then git init -b main; fi
if ! git remote get-url origin >/dev/null 2>&1; then
  read -rp 'GitHub repository (owner/LevelShare): ' repo
  [[ "$repo" =~ ^[A-Za-z0-9_-]+/[A-Za-z0-9_.-]+$ ]] || { echo 'Invalid repository'; exit 1; }
  git remote add origin "https://github.com/$repo.git"
fi
if ! git var GIT_AUTHOR_IDENT >/dev/null 2>&1; then
  user=$(gh api user --jq .login)
  uid=$(gh api user --jq .id)
  git config user.name "$user"
  git config user.email "$uid+$user@users.noreply.github.com"
fi
git add -- src CMakeLists.txt mod.json .github/workflows/build.yml publish.sh .gitignore
if ! git diff --cached --quiet; then git commit -m "${1:-Update LevelShare}"; fi
git push -u origin HEAD:main
echo 'Upload complete. GitHub Actions starts automatically on push.'
gh repo view --json url --jq '.url + "/actions"'
