"""The fixture port's gate: it fails while a file named gate_fails is in the port's root."""

import os
import sys

if os.path.exists("gate_fails"):
    print("gate: gate_fails is here, so the gate fails")
    sys.exit(1)
print("gate: passed")
