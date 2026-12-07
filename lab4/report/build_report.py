"""Build the course LaTeX report using the original Python entry point."""
from pathlib import Path
import subprocess

if __name__ == "__main__":
    subprocess.run(["make"], cwd=Path(__file__).resolve().parent, check=True)
