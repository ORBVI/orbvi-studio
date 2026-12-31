import json
import sys
from pathlib import Path

import pytest

from calibration_workflow.device import control
from calibration_workflow.installation import archive_directory, create_archive_directory, install, list_archives
from calibration_workflow.jobs import create_job
from calibration_workflow.store import Store


def test_installation_gate_blocks_capture_sn_write_and_a_freeze(tmp_path):
    store=Store(tmp_path/'data');config={'sdk':{'library':sys.executable}}
    with store.device_control():
        with pytest.raises(ValueError,match='正在安装'):
            create_job(store,config,{'kind':'capture_b','sn':'unit','host':'unit.invalid'})
        with pytest.raises(ValueError,match='正在安装'):
            control(store,config,{'host':'unit.invalid','target_sn':'ORBVI123456789',
                'expected_saved_sn':'old','expected_active_sn':'old'},write=True)
        with pytest.raises(ValueError,match='正在安装'):
            store.freeze_a('missing','unused')
    assert not store.list()
    job=create_job(store,config,{'kind':'capture_b','sn':'unit','host':'unit.invalid'})
    assert job['status']=='queued'


def test_archive_lookup_rejects_traversal_and_symlink(tmp_path):
    from uuid import uuid4
    root=tmp_path/'archives';root.mkdir();settings={'archive_root':str(root)}
    with pytest.raises(ValueError):archive_directory(settings,'../outside')
    ident=str(uuid4());outside=tmp_path/'outside';outside.mkdir();(root/ident).symlink_to(outside,target_is_directory=True)
    with pytest.raises(ValueError):archive_directory(settings,ident)


def test_corrupted_package_never_invokes_sdk(tmp_path,monkeypatch):
    from calibration_workflow.store import write_json
    directory=tmp_path/'archive';directory.mkdir();(directory/'package.json').write_text('tampered')
    write_json(directory/'receipt.json',{'package_sha256':'0'*64})
    def reject(*args,**kwargs):raise AssertionError('SDK must not run for corrupt input')
    monkeypatch.setattr('calibration_workflow.installation.subprocess.run',reject)
    with pytest.raises(ValueError,match='SHA'):
        install(Store(tmp_path/'data'),{},directory)


def test_second_attempt_is_not_automatically_uploaded(tmp_path,monkeypatch):
    from calibration_workflow.store import write_json
    directory=tmp_path/'archive';directory.mkdir();(directory/'install').mkdir();write_json(directory/'receipt.json',{})
    def reject(*args,**kwargs):raise AssertionError('SDK must not re-upload an existing attempt')
    monkeypatch.setattr('calibration_workflow.installation.subprocess.run',reject)
    with pytest.raises(ValueError,match='已有安装尝试'):
        install(Store(tmp_path/'data'),{},directory)


def test_sn_archives_preserve_previous_exports_and_legacy_lookup(tmp_path):
    from uuid import uuid4
    from calibration_workflow.store import sha256, write_json
    root=tmp_path/'archives';settings={'archive_root':str(root),'helper':sys.executable}
    first=create_archive_directory(settings,'ORBVI2026HSXZZ')
    second=create_archive_directory(settings,'ORBVI2026HSXZZ')
    legacy=root/str(uuid4());legacy.mkdir()
    for index,path in enumerate((first,second,legacy)):
        write_json(path/'receipt.json',{'b_job_id':'b','created':str(index),'helper_sha256':sha256(sys.executable)})
        assert archive_directory(settings,path.name)==path
    assert first!=second and first.parent==second.parent==root/'ORBVI2026HSXZZ'
    assert len(list_archives(settings,'b'))==3
    duplicate=root/'other'/first.name;duplicate.mkdir(parents=True)
    with pytest.raises(ValueError,match='重复'):archive_directory(settings,first.name)


def test_sn_cannot_escape_archive_root_or_follow_link(tmp_path):
    root=tmp_path/'archives';settings={'archive_root':str(root)}
    path=create_archive_directory(settings,'../unsafe/name')
    assert path.parent.parent==root and path.is_dir()
    outside=tmp_path/'outside';outside.mkdir()
    (root/'linked-sn').symlink_to(outside,target_is_directory=True)
    with pytest.raises(ValueError,match='符号链接'):create_archive_directory(settings,'linked-sn')
    from uuid import uuid4
    escaped=outside/str(uuid4());escaped.mkdir()
    with pytest.raises(ValueError):archive_directory(settings,escaped.name)
