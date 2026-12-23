#!/bin/bash
# A copied example (Docs/sdk-setup.md) is not a git repo. una-version.sh used
# to treat that failure as dubious ownership and store the rev-parse error
# text in the global safe.directory. This runs the script against an empty
# directory with an isolated GIT_CONFIG_GLOBAL.
set -eu

unset BUILD_VERSION

script_dir=$(cd "$(dirname "$0")" && pwd)
empty=$(mktemp -d)
inside=""
cfg=$(mktemp)
export GIT_CONFIG_GLOBAL="$cfg"

cleanup() {
  rm -rf "$empty" ${inside:+"$inside"} ${owned:+"$owned"} ${fake:+"$fake"}
  rm -f "$cfg" ${log:+"$log"}
}
trap cleanup EXIT

# Git walks parent directories looking for .git. The ceiling is a directory
# it must not enter, so it has to be the temp directory's parent. Listing the
# temp directory itself does not stop the walk. This is what happens when
# TMPDIR sits inside a checkout.
out=$(GIT_CEILING_DIRECTORIES="$(dirname "$empty")" bash "$script_dir/una-version.sh" "$empty")

status=0
if git config --global --get-regexp '^safe\.' >/dev/null 2>&1; then
  echo "safe.directory was written outside a repository:" >&2
  git config --global --get-regexp '^safe\.' >&2
  status=1
fi

case "$out" in
  *BUILD_VERSION=0.0.0-dev*) ;;
  *) echo "expected BUILD_VERSION=0.0.0-dev, got: $out" >&2; status=1 ;;
esac

# Same check with the empty directory created inside this checkout. Without
# the ceiling, rev-parse finds the SDK repo and the assertion above is a
# false failure.
inside=$(mktemp -d "$script_dir/.una-version-empty.XXXXXX")
out=$(GIT_CEILING_DIRECTORIES="$(dirname "$inside")" bash "$script_dir/una-version.sh" "$inside")
case "$out" in
  *BUILD_VERSION=0.0.0-dev*) ;;
  *) echo "directory inside the checkout was treated as the SDK repo: $out" >&2; status=1 ;;
esac

# Ownership failure used to run `git config --global safe.directory '*'`,
# and later a one-shot `git -c safe.directory=*`. Either one trusts the
# checkout, so a later git status runs its core.fsmonitor hook or an alias.
# A fake git reports dubious ownership. The script must not pass -c and must
# not invoke `git config`. The version stays the default.
owned=$(mktemp -d)
fake=$(mktemp -d)
log=$(mktemp)
cat > "$fake/git" << 'EOF'
#!/bin/bash
printf '%s\n' "$*" >> "$CALL_LOG"
if [ "$1" = "config" ]; then
  echo "git config was invoked: $*" >> "$CALL_LOG"
  exit 0
fi
# Ownership errors are translated. This one is not the English phrase.
# Only a -c safe.directory invocation may succeed.
if [ "$1" != "-c" ]; then
  echo "fatal: détection d'un propriétaire douteux" >&2
  exit 128
fi
case " $* " in
  *" --show-toplevel "*) echo "$OWNED_TOP"; exit 0 ;;
  *" describe "*) echo "sdk-v1.2.3"; exit 0 ;;
  *" status "*) exit 0 ;;
  *" rev-parse "*) echo "abc1234"; exit 0 ;;
esac
exit 1
EOF
chmod +x "$fake/git"

cleanup() {
  rm -rf "$empty" "$inside" "$owned" "$fake" ${repo:+"$repo"}
  rm -f "$cfg" "$log"
}
trap cleanup EXIT

out=$(
  unset GIT_CONFIG_COUNT GIT_CONFIG_KEY_0 GIT_CONFIG_VALUE_0
  export CALL_LOG="$log" OWNED_TOP="$owned"
  export PATH="$fake:$PATH"
  bash "$script_dir/una-version.sh" "$owned"
) || true

if grep -q "git config was invoked" "$log"; then
  echo "dubious-ownership path wrote git config:" >&2
  cat "$log" >&2
  status=1
fi
if grep -q -- "-c" "$log" || grep -q "safe.directory" "$log"; then
  echo "dubious-ownership path overrode safe.directory:" >&2
  cat "$log" >&2
  status=1
fi
if git config --global --get-regexp '^safe\.' >/dev/null 2>&1; then
  echo "safe.directory was written for a dubious repository:" >&2
  git config --global --get-regexp '^safe\.' >&2
  status=1
fi
case "$out" in
  *BUILD_VERSION=0.0.0-dev*) ;;
  *) echo "dubious-ownership path should keep the default version, got: $out" >&2; status=1 ;;
esac

# On a release tag, uncommitted changes must show in the version.
repo=$(mktemp -d)
git -C "$repo" init -q
git -C "$repo" config core.autocrlf false
printf 'one\n' > "$repo/file.txt"
git -C "$repo" add file.txt
git -C "$repo" -c user.name=test -c user.email=test@example.com -c commit.gpgsign=false \
  commit -q -m "release"
git -C "$repo" -c tag.gpgsign=false tag v1.2.3

expect_version() {
  local got
  got=$(bash "$script_dir/una-version.sh" "$repo" 2>/dev/null | sed -n 's/^BUILD_VERSION=//p')
  if [ "$got" != "$2" ]; then
    echo "$1: expected $2, got: $got" >&2
    status=1
  fi
}

expect_version "clean tag" "1.2.3"
printf 'new source\n' > "$repo/new.cpp"
expect_version "tag with an untracked file" "1.2.3-dirty"
rm "$repo/new.cpp"
mkdir "$repo/build"
printf '*\n' > "$repo/build/.gitignore"
expect_version "tag with ignored build output" "1.2.3"
# A Windows checkout read by a Linux container: CRLF files, no autocrlf set, and
# file times that differ from the index, so git compares the contents.
rm "$repo/file.txt"
git -C "$repo" -c core.autocrlf=true checkout -q -- file.txt
touch -t 200101010000 "$repo/file.txt"
expect_version "tag checked out with CRLF line endings" "1.2.3"
printf 'two\n' > "$repo/file.txt"
expect_version "tag with a changed file" "1.2.3-dirty"
git -C "$repo" add file.txt
expect_version "tag with a staged change" "1.2.3-dirty"

# The same after a commit on top of the tag.
git -C "$repo" -c user.name=test -c user.email=test@example.com -c commit.gpgsign=false \
  commit -q -m "change"
after="1.2.3-1-$(git -C "$repo" rev-parse --short=7 HEAD)"
expect_version "clean commit after the tag" "$after"
rm "$repo/file.txt"
git -C "$repo" -c core.autocrlf=true checkout -q -- file.txt
touch -t 200101010000 "$repo/file.txt"
expect_version "commit after the tag checked out with CRLF line endings" "$after"
printf 'three\n' > "$repo/file.txt"
expect_version "commit after the tag with a changed file" "$after-dirty"

exit "$status"
