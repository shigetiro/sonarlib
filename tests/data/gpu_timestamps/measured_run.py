# gpu_timestamps_analyze's measured run, a stand-in for the port's --measure that needs no GPU: it writes rows.txt
# beside it where the tool asks the layer to write its rows, then prints a play line holding "refused-frames 0" before
# the measure line's "frames 200", as the port's two lines are.
import os
import shutil
import sys

shutil.copyfile(os.path.join(os.path.dirname(os.path.abspath(__file__)), "rows.txt"), os.environ["GPU_TIMESTAMPS_OUT"])
print(f"ac_port: play tick 557 refused-frames 0 scale {sys.argv[1]}")
print("ac_port: measure kit frames 200 ticks 199")
