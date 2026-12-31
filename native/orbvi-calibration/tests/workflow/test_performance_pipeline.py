"""Preparation, cache provenance and input integrity across the optimized path."""
import json
import sys
from pathlib import Path

import pytest

from calibration_workflow.adapters import artifacts
from calibration_workflow.jobs import create_job, prepare_inputs
from calibration_workflow.progress import PhaseProgress
from calibration_workflow.samples import seal_capture_dataset
from calibration_workflow.store import Store, read_json, sha256, write_json
from test_guidance import IDS, record, view
from test_workbench import a_data, config


def capture_fixture(tmp_path, cached=False):
    store=Store(tmp_path/'data');tools=config([sys.executable])
    capture=create_job(store,tools,{'kind':'capture_a','sn':'unit','host':'unit.invalid',
        'columns':11,'rows':8,'square_mm':50})
    root=store.directory(capture['id']);out=root/'output';out.mkdir()
    (out/'capture.mcap').write_bytes(b'original recording')
    (root/'guidance').mkdir()
    row=record(1,{r:view(r,100,cx=300,cy=400,size=280) for r in IDS})
    (root/'guidance/detections.jsonl').write_text(json.dumps(row)+'\n')
    write_json(out/'image-index.json',{'complete':True,'roles':{
        r:{'camera_id':i,'timestamps_ns':['100']} for r,i in IDS.items()}})
    groups=[{'key':'0','source_index':0,'usable_roles':['front','right'],
        'views':{r:{'camera_id':i,'timestamp_ns':'100'} for r,i in IDS.items()}}]
    if cached:
        for role in IDS:
            image=out/f'calibration-dataset/frames/{role}/0.jpg';image.parent.mkdir(parents=True)
            image.write_bytes(('original-'+role).encode())
        write_json(out/'selected-samples.json',{'groups':groups})
    files=artifacts(root)
    if cached:seal_capture_dataset(root,capture['request'],files)
    store.finish(capture['id'],'succeeded',{'capture_complete':True,'artifacts':files})
    data={**a_data(tmp_path/'unused'),'clock':'sensor','sn':'unit','capture_job_id':capture['id']}
    return store,tools,store.get(capture['id']),data


def test_submit_does_not_copy_raw_recording_and_deduplicates_inflight(tmp_path,monkeypatch):
    store,tools,capture,data=capture_fixture(tmp_path)
    def forbidden(*args,**kwargs):raise AssertionError('HTTP submission must not copy big inputs')
    monkeypatch.setattr('calibration_workflow.jobs.snapshot',forbidden)
    first=create_job(store,tools,data,defer_preparation=True)
    second=create_job(store,tools,data,defer_preparation=True)
    assert first['id']==second['id']
    assert not (store.directory(first['id'])/'inputs/capture.mcap').exists()
    assert len(store.list())==2
    assert len(list((store.root/'jobs').iterdir()))==2


def test_worker_preparation_rejects_changed_raw_input(tmp_path):
    store,tools,capture,data=capture_fixture(tmp_path)
    job=create_job(store,tools,data,defer_preparation=True)
    (store.directory(capture['id'])/'output/capture.mcap').write_bytes(b'changed')
    with pytest.raises(ValueError,match='SHA'):
        prepare_inputs(job['request'],PhaseProgress(store.directory(job['id'])/'solve-progress.json'))


def test_complete_cache_keeps_all_companions_without_copying_mcap(tmp_path):
    store,tools,capture,data=capture_fixture(tmp_path,cached=True)
    job=create_job(store,tools,data,defer_preparation=True);req=job['request'];root=store.directory(job['id'])
    assert req['cached_dataset'] is True
    assert not any(x['path'].endswith('.mcap') for x in req['inputs'])
    prepare_inputs(req,PhaseProgress(root/'solve-progress.json'))
    assert set(p.parent.name for p in (root/'dataset/frames').glob('*/*.jpg'))==set(IDS)
    for role in IDS:
        assert (root/f'dataset/frames/{role}/0.jpg').read_bytes()==('original-'+role).encode()
    selected=read_json(req['sample_selection']['manifest'])
    assert selected['sources'][0]['sha256']==sha256(store.directory(capture['id'])/'output/capture.mcap')
    # Every consumed image is independently frozen and still checked before/after solving.
    assert all(sha256(i['path'])==i['sha256'] for i in req['inputs'])


def test_cache_corruption_is_rejected_instead_of_silently_reused(tmp_path):
    store,tools,capture,data=capture_fixture(tmp_path,cached=True)
    job=create_job(store,tools,data,defer_preparation=True)
    (store.directory(capture['id'])/'output/calibration-dataset/frames/rear/0.jpg').write_bytes(b'wrong camera bytes')
    with pytest.raises(ValueError,match='SHA'):
        prepare_inputs(job['request'],PhaseProgress(store.directory(job['id'])/'solve-progress.json'))
    store.finish(job['id'],'failed')
    manifest=store.directory(capture['id'])/'output/calibration-dataset.json'
    manifest.write_text('{}')
    with pytest.raises(ValueError,match='清单 SHA'):
        create_job(store,tools,data,defer_preparation=True)


def test_capture_hash_is_computed_once_and_bound_to_cached_images(tmp_path,monkeypatch):
    import calibration_workflow.adapters as adapter
    store,tools,capture,data=capture_fixture(tmp_path)
    root=store.directory(capture['id']);out=root/'output'
    selected={'groups':[]};write_json(out/'selected-samples.json',selected)
    calls=[];original=adapter.sha256
    def tracked(path):
        calls.append(Path(path));return original(path)
    monkeypatch.setattr(adapter,'sha256',tracked)
    files=adapter.artifacts(root)
    seal_capture_dataset(root,capture['request'],files)
    assert calls.count(out/'capture.mcap')==1
    assert read_json(out/'selected-samples.json')['source_sha256']==sha256(out/'capture.mcap')


def test_calibration_sampling_defaults_apply_only_to_station_a(tmp_path):
    store=Store(tmp_path/'data');tools=config([sys.executable])
    a=create_job(store,tools,{'kind':'capture_a','sn':'unit','host':'unit.invalid',
        'columns':11,'rows':8,'square_mm':50})
    p=a['request']['parameters']
    assert p['storage_mode']=='calibration_samples'
    assert p['sample_max_groups']==0 and p['sample_max_bytes']==0
    assert p['sample_rate_hz']==5
    assert p['sample_min_free_bytes']==1024*1024*1024
    assert p['duration_sec']==600
    store.finish(a['id'],'cancelled')
    b=create_job(store,tools,{'kind':'capture_b','sn':'unit','host':'unit.invalid'})
    assert b['request']['parameters']['with_lidar'] is True
    assert b['request']['parameters']['duration_sec']==0
    assert 'storage_mode' not in b['request']['parameters']
    store.finish(b['id'],'cancelled')
    diagnostic=create_job(store,tools,{'kind':'capture_a','sn':'unit','host':'unit.invalid',
        'columns':11,'rows':8,'square_mm':50,'storage_mode':'full_recording'})
    assert diagnostic['request']['parameters']['duration_sec']==0
    assert 'sample_max_groups' not in diagnostic['request']['parameters']


def test_capture_task_archives_all_rate_limited_candidates_before_solve_dedup(tmp_path, monkeypatch):
    from calibration_workflow import native_task
    from calibration_workflow.samples import select_groups
    rows = [record(i, {r:view(r,i*200_000_000,cx=300,cy=400,size=280) for r in IDS})
            for i in (1,2)]
    index = {'complete':True,'roles':{r:{'camera_id':i,'timestamps_ns':['200000000','400000000']}
                                        for r,i in IDS.items()}}
    class CaptureSDK:
        def __init__(self, library): pass
        def capture(self, *args, **kwargs):
            assert read_json(kwargs['sampling_config']) == {
                'max_groups':0,'max_bytes':'0','max_rate_hz':5,'max_skew_ns':0,
                'min_free_bytes':str(1024**3),'policy':'FailOnLoss','allow_stream_gaps':False}
            (tmp_path/'guidance').mkdir()
            (tmp_path/'guidance/detections.jsonl').write_text(''.join(json.dumps(r)+'\n' for r in rows))
            (tmp_path/'output/capture.mcap').write_bytes(b'complete original candidate recording')
            write_json(tmp_path/'output/image-index.json', index)
            write_json(tmp_path/'output/capture-report.json', {'sampled_groups':2})
        def export_selected(self, recording, selection, dataset):
            for line in selection.read_text(encoding="utf-8").splitlines():
                key,role,ident,stamp=line.split('\t')
                assert ident == IDS[role]
                target=dataset/'frames'/role/(key+'.jpg');target.parent.mkdir(parents=True,exist_ok=True)
                target.write_bytes(('original-'+role+'-'+stamp).encode())
    request={'kind':'capture_a','tool':{'library':'fixture'},'sn':'unit','guidance_rules':{},
        'parameters':{'host':'unit.invalid','port':18088,'duration_sec':600,'guidance':True,
            'board':{'columns':11,'rows':8,'square_mm':50},'max_skew_ns':0,
            'storage_mode':'calibration_samples','sample_rate_hz':5,'sample_max_groups':0,'sample_max_bytes':0}}
    job_input=tmp_path/'job-input.json';write_json(job_input,request)
    monkeypatch.setattr(native_task,'SDK',CaptureSDK)
    monkeypatch.setattr(native_task.signal,'signal',lambda *args:None)
    monkeypatch.setattr(sys,'argv',['native_task','--job-input',str(job_input)])
    native_task.main()
    selected=read_json(tmp_path/'output/selected-samples.json')
    assert selected['policy']=='complete_board_rate_v1' and selected['selected_groups']==2
    assert len(list((tmp_path/'output/calibration-dataset/frames').glob('*/*.jpg')))==8
    import zipfile
    with zipfile.ZipFile(tmp_path/'output/calibration-samples.zip') as z:
        assert z.testzip() is None
        assert len([n for n in z.namelist() if n.endswith('.jpg')])==8
    # Both original poses survive capture and remain independently reversible;
    # the solver still selects just one of these identical observations.
    assert len(select_groups([{'records':rows,'index':index}],request['parameters']['board'],0,'sensor'))==1


@pytest.mark.skipif(not __import__('os').getenv('HSCALIB_SDK_BRIDGE'),reason='requires native SDK bridge')
def test_sampling_abi_rejects_null_endpoint_without_connecting(tmp_path):
    from calibration_workflow.native_sdk import SDK
    sdk=SDK(__import__('os').environ['HSCALIB_SDK_BRIDGE'])
    with pytest.raises(RuntimeError,match='null string argument'):
        sdk.capture(None,18088,'unit',tmp_path/'capture.mcap',tmp_path/'report.json',1,False,
            lambda:False,lambda _:None,guidance_directory=tmp_path/'guidance',
            board={'columns':11,'rows':8},sampling_config=tmp_path/'policy.json')
    assert not (tmp_path/'capture.mcap').exists()
