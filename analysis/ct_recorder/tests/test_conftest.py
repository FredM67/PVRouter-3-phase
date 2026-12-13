"""The firmware folder the golden program builds against: found by pattern, in either repository."""

import pytest

from .conftest import firmware_dir


def test_firmware_dir_found_by_pattern(tmp_path):
    (tmp_path / "Mk2_1phase_RFdatalog_temp").mkdir()
    assert firmware_dir(tmp_path).name == "Mk2_1phase_RFdatalog_temp"


def test_firmware_dir_refuses_none_or_two(tmp_path):
    with pytest.raises(RuntimeError, match=r"Mk2_\*phase_RFdatalog_temp"):
        firmware_dir(tmp_path)
    (tmp_path / "Mk2_1phase_RFdatalog_temp").mkdir()
    (tmp_path / "Mk2_3phase_RFdatalog_temp").mkdir()
    with pytest.raises(RuntimeError, match="2 folders"):
        firmware_dir(tmp_path)


def test_this_repository_has_one():
    from .conftest import REPO

    assert firmware_dir(REPO).name.endswith("phase_RFdatalog_temp")
