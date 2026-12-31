"""Run the calibration job worker: ``python -m calibration_workflow worker --data DIR``."""
import argparse

from .worker import work

parser = argparse.ArgumentParser(description="ORBVI Studio calibration job worker")
commands = parser.add_subparsers(dest="command", required=True)
worker = commands.add_parser("worker")
worker.add_argument("--once", action="store_true")
worker.add_argument("--data", default=".local/data")
args = parser.parse_args()
work(args.data, args.once)
