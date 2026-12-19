#!/bin/sh
# Differential test: re-run with one command. Usage: sh tests/run.sh [--cases N] [--seed S] [--only TEXT]
# Exit code 0 = the translation matches the real CPU exactly; 1 = differences (tests/output/report.txt).
cd "$(dirname "$0")/.."
exec py -3 tests/run_tests.py "$@"
