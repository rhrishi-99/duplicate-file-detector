# Duplicate File Detector

A read-only CLI that scans one directory tree and reports sets of files with identical content.

## Language

**Duplicate group**:
A set of regular files with identical content that spans at least two distinct filesystem objects. Paths that are all hard links to one object never form a group.
_Avoid_: Duplicate set, cluster

**Redundant copy**:
Every distinct filesystem object in a duplicate group except one. A group with *k* distinct objects has *k − 1* redundant copies.
_Avoid_: Extra file, dupe

**Reclaimable space**:
The size of one file multiplied by its group's redundant copies, summed over all groups. Hard-link paths contribute nothing.

**Hard link**:
An additional path to a filesystem object that another listed path already refers to. Listed in output and marked `(hard link)`, never counted as a redundant copy.

**Scanned file**:
A regular file discovered during traversal after exclusions, whether or not it was later skipped. Symlinks and special files are not scanned files.
_Avoid_: Processed file, checked file

**Skipped item**:
An entry that could not be read, or a file that changed or vanished mid-scan. A file can be both scanned and skipped.
_Avoid_: Failed file, error file

**Exclusion**:
A directory named with `--exclude`, pruned with its whole subtree before any content is read.
_Avoid_: Ignore, blacklist

## Acting on duplicates

**Kept file**:
The one distinct filesystem object in a duplicate group that an action never touches, chosen by the `--keep` rule.
_Avoid_: Original, master

**Action**:
Deleting or moving the paths of every other object in a duplicate group, after the user confirms the group.
_Avoid_: Cleanup, dedupe

**Failed action**:
A path that was not deleted or moved, because of an error or because it no longer matched the kept file byte for byte.
