"""py2app entry point. Kept outside the claude_status package on purpose:
py2app runs the APP script directly as __main__, not as a module within its
package, so menubar.py's relative imports (`from . import accounts`) would
break if it were pointed at directly. Importing it here instead makes
Python load it properly as `claude_status.menubar`, where those relative
imports resolve normally.
"""
from claude_status.menubar import main

if __name__ == "__main__":
    main()
