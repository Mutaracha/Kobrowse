import pathlib
import subprocess
import tempfile
import unittest


class OperationCancelTest(unittest.TestCase):
    def test_competing_cancel_and_publication(self):
        root = pathlib.Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            executable = pathlib.Path(tmp) / "operation-cancel-test"
            subprocess.run(["c++", "-std=c++11", "-Wall", "-Wextra", "-pthread",
                            str(root / "tests/operation_cancel_test.cc"), "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
