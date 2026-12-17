"""Tests for the Matrix page mock server (../mock/matrixmock.py).

Run: SOURCES/WEBAPP/ESP32/test/run.sh
"""
import json
import math
import os
import sys
import threading
import urllib.error
import urllib.request

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'mock'))

import matrixmock  # noqa: E402
import aurorafilter as af  # noqa: E402  (put on the path by matrixmock)

EXAMPLE = os.path.join(HERE, '..', '..', '..', 'filterfile', 'example.txt')


@pytest.fixture
def url():
    m = matrixmock.Matrix()
    matrixmock.demo(m)
    srv = matrixmock.make_server(port=0, matrix=m, quiet=True)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    yield 'http://127.0.0.1:%d' % srv.server_address[1]
    srv.shutdown()
    srv.server_close()


def call(url, path, body=None):
    """(status, text) of a GET, or of a POST of body (a dict is sent as JSON)."""
    if isinstance(body, dict):
        body = json.dumps(body)
    req = urllib.request.Request(url + path, None if body is None else body.encode('utf-8'))
    try:
        with urllib.request.urlopen(req) as r:
            return r.status, r.read().decode('utf-8')
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode('utf-8')


def state(url):
    return json.loads(call(url, '/matrix')[1])


def test_serves_the_firmware_page_and_css(url):
    status, html = call(url, '/')
    assert status == 200
    assert html.startswith('<!DOCTYPE html>\n<html')
    assert '<script>' in html and html.rstrip().endswith('</html>')
    assert call(url, '/dark.css')[0] == 200


def test_state_has_what_the_page_reads(url):
    s = state(url)
    for key in ('preset', 'presetname', 'sources', 'routes', 'links', 'spdifout', 'spdifopts', 'types', 'choices',
                'delaymax', 'buses', 'outs'):
        assert key in s
    assert len(s['choices']) == 26 and len(s['buses']) == 4 and len(s['outs']) == 8
    out = s['outs'][0]
    for key in ('name', 'route', 'mute', 'gain', 'gainBypass', 'polarity', 'delayUs', 'delaySamples',
                'delayMm', 'delayBypass', 'slots', 'budget', 'used', 'free'):
        assert key in out
    assert 'avail' in out['slots'][0]


def test_names_say_input_and_output_channels(url):
    s = state(url)
    assert s['routes'] == ['Input 1', 'Input 2', 'Input 1 + Input 2', 'Input 1.1', 'Input 2.1']
    assert [b['name'] for b in s['buses']][:2] == ['Input 1', 'Input 2']
    call(url, '/matrix', {'link': {'side': 'bus', 'op': 'add'}})
    status, body = call(url, '/matrix', {'link': {'side': 'bus', 'i': 0, 'aspect': 'delay', 'ch': 0, 'on': True}})
    assert status == 400 and 'Input channels have no delay link' in body
    assert state(url)['links']['bus']['links'][0]['name'] == 'Input A'


def test_serves_four_input_channels_of_which_input_3_4_are_filter_only(url):
    s = state(url)
    assert s['nbus'] == 4 and [b['name'] for b in s['buses']] == ['Input 1', 'Input 2', 'Input 1.1', 'Input 2.1']
    assert [b.get('after') for b in s['buses']] == [None, None, 0, 1]
    for b in s['buses'][2:]:
        assert not {'source', 'mute', 'gain', 'gainBypass'} & set(b)
        assert {'name', 'slots', 'budget', 'used', 'free'} <= set(b)
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 2, 'mute': True}) == (400, 'Input 1.1 has no mute')
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 3, 'source': 0}) == (400, 'Input 2.1 has no source')
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 2, 'gain': -3}) == (400, 'Input 1.1 has no gain')
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 2, 'slot': {'op': 'add'}, 'preset': 0})[0] == 200
    assert state(url)['buses'][2]['used'] == 1
    # a Preset holds their name and Slots only and switches back
    call(url, '/preset', {'pre': 3})
    assert state(url)['buses'][2]['used'] == 0
    call(url, '/preset', {'pre': 0})
    assert state(url)['buses'][2]['used'] == 1
    exported = json.loads(call(url, '/preset.param')[1])
    assert exported['v'] == 5 and set(exported['buses'][2]) == {'name', 'slots'}
    # their only Links cell is Filters
    assert link(url, side='bus', op='add')[0] == 200
    cells = state(url)['links']['bus']['links'][0]['cells']
    assert cells['mute'] == [False, False, 'n/a', 'n/a'] and cells['filters'] == [False] * 4
    assert link(url, side='bus', i=0, aspect='gain', ch=2, on=True) == (400, 'Input 1.1 has no gain')
    assert link(url, side='bus', i=0, aspect='filters', ch=2, on=True)[0] == 200


def test_outputs_route_from_input_3_and_4(url):
    assert call(url, '/matrix', {'ch': 'out', 'idx': 0, 'route': 3, 'preset': 0})[0] == 200
    assert call(url, '/matrix', {'ch': 'out', 'idx': 1, 'route': 4, 'preset': 0})[0] == 200
    assert call(url, '/matrix', {'ch': 'out', 'idx': 1, 'route': 5}) == (400, 'no such route')
    s = state(url)
    assert [s['outs'][0]['route'], s['outs'][1]['route']] == [3, 4]
    exported = call(url, '/preset.param')[1]
    call(url, '/preset', {'pre': 3})
    assert call(url, '/matrix/import?preset=3', exported)[0] == 200
    s = state(url)
    assert [s['outs'][0]['route'], s['outs'][1]['route']] == [3, 4]


def test_a_two_input_plugin_keeps_three_routes():
    assert matrixmock.Matrix(nbus=2, nbusgain=2).state()['routes'] == ['Input 1', 'Input 2', 'Input 1 + Input 2']


def test_channel_names_are_unique_per_side_and_label_the_routes(url):
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 0, 'name': 'Main L', 'preset': 0})[0] == 200
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 1, 'name': ' MAIN L', 'preset': 0}) == \
        (400, 'the name " MAIN L" is already taken by Input 1 (Main L)')
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 1, 'name': 'Input 1', 'preset': 0})[0] == 400
    assert call(url, '/matrix', {'ch': 'out', 'idx': 7, 'name': 'Main L', 'preset': 0})[0] == 200  # other side
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 1, 'name': 'Main R', 'preset': 0})[0] == 200
    assert state(url)['routes'] == ['Main L', 'Main R', 'Main L + Main R', 'Input 1.1', 'Input 2.1']


def test_import_numbers_duplicate_names_but_a_stored_preset_keeps_them(url):
    doc = json.loads(call(url, '/preset.param')[1])
    doc['buses'][0]['name'] = doc['buses'][1]['name'] = 'Sub'
    for o, name in enumerate(['Output 3', 'Mid (2)', 'Output 3', 'Mid (2)', 'Mid']):
        doc['outs'][o]['name'] = name
    assert call(url, '/matrix/import?preset=0', json.dumps(doc))[0] == 200
    s = state(url)
    assert [c['name'] for c in s['buses']] == ['Sub (1)', 'Sub (2)', 'Input 1.1', 'Input 2.1']
    assert [c['name'] for c in s['outs'][:5]] == ['Output 3 (2)', 'Mid (2)', 'Output 3', 'Mid (3)', 'Mid']
    m = matrixmock.Matrix()
    m.load_preset(doc)  # a stored Preset
    assert m.state()['routes'][:3] == ['Sub (Input 1)', 'Sub (Input 2)', 'Sub (Input 1) + Sub (Input 2)']


def test_patch_is_checked_like_the_firmware(url):
    assert call(url, '/matrix', {'ch': 'out', 'idx': 1, 'gain': -6.5, 'preset': 0})[0] == 200
    assert state(url)['outs'][1]['gain'] == -6.5
    assert call(url, '/matrix', {'ch': 'out', 'idx': 1, 'gain': 13, 'preset': 0}) == (400, 'gain out of range')
    assert call(url, '/matrix', {'ch': 'out', 'idx': 1, 'gain': 0, 'preset': 2})[0] == 409
    assert call(url, '/matrix', {'ch': 'bus', 'idx': 0, 'polarity': True}) == (400, 'Input channels have no polarity')
    assert call(url, '/matrix', {'ch': 'out', 'idx': 1, 'name': 'ääääääääX'}) == (400, 'name too long')


def test_slots_respect_the_biquad_budget(url):
    for _ in range(10):
        assert call(url, '/matrix', {'ch': 'out', 'idx': 7, 'slot': {'op': 'add'}})[0] == 200
    assert call(url, '/matrix', {'ch': 'out', 'idx': 7, 'slot': {'op': 'add'}}) == (400, 'no biquads left')
    assert state(url)['outs'][7]['free'] == 0


def link(url, **f):
    return call(url, '/matrix', {'link': f, 'preset': 0})


def test_demo_has_links_with_held_cells(url):
    links = state(url)['links']['out']
    assert links['max'] == 8 and state(url)['links']['bus']['max'] == 4 and links['aspects'] == ['mute', 'filters', 'gain', 'delay', 'polarity']
    assert [l['name'] for l in links['links']] == ['Woofers', 'Tweeters']
    tweeters = links['links'][1]['cells']
    assert tweeters['mute'][:5] == ['held by Woofers'] * 4 + [False]
    assert tweeters['filters'][:4] == ['held by Woofers', 'held by Woofers', True, True]


def test_links_tick_copy_and_follow(url):
    call(url, '/matrix', {'ch': 'out', 'idx': 4, 'gain': -4, 'preset': 0})
    call(url, '/matrix', {'ch': 'out', 'idx': 5, 'gain': 2, 'preset': 0})
    assert link(url, side='out', op='add')[0] == 200
    assert state(url)['links']['out']['links'][2]['name'] == 'Output A'  # the first free default name
    for ch in (4, 5):
        assert link(url, side='out', i=2, aspect='gain', ch=ch, on=True)[0] == 200
    assert state(url)['outs'][5]['gain'] == -4  # copied from the first tick
    call(url, '/matrix', {'ch': 'out', 'idx': 5, 'gain': -9, 'preset': 0})
    assert state(url)['outs'][4]['gain'] == -9
    assert link(url, side='out', i=2, aspect='mute', ch=0, on=True) == (400, 'Woofer L is in Woofers for mute')
    for _ in range(5):
        assert link(url, side='out', op='add')[0] == 200
    assert state(url)['links']['out']['links'][7]['name'] == 'Output F'  # two of the eight have other names
    assert link(url, side='out', op='add') == (400, 'Outputs have at most 8 Links')
    for _ in range(4 - len(state(url)['links']['bus']['links'])):
        assert link(url, side='bus', op='add')[0] == 200
    assert link(url, side='bus', op='add') == (400, 'Inputs have at most 4 Links')
    assert link(url, side='out', i=2, op='del')[0] == 200
    call(url, '/matrix', {'ch': 'out', 'idx': 5, 'gain': 1, 'preset': 0})
    assert state(url)['outs'][4]['gain'] == -9  # deleting keeps the values
    assert call(url, '/matrix', {'ch': 'out', 'idx': 0, 'link': 'A'}) == (400, 'unknown field link')


def test_polarity_links_output_channels_only(url):
    call(url, '/matrix', {'ch': 'out', 'idx': 6, 'polarity': True, 'preset': 0})
    assert link(url, side='out', op='add')[0] == 200
    for ch in (6, 7):
        assert link(url, side='out', i=2, aspect='polarity', ch=ch, on=True)[0] == 200
    assert state(url)['outs'][7]['polarity'] is True  # copied from the first tick
    call(url, '/matrix', {'ch': 'out', 'idx': 7, 'polarity': False, 'preset': 0})
    assert state(url)['outs'][6]['polarity'] is False
    assert json.loads(call(url, '/preset.param')[1])['links']['out'][2]['polarity'] == [6, 7]
    assert 'polarity' not in state(url)['links']['bus']['aspects']
    assert link(url, side='bus', op='add')[0] == 200
    assert link(url, side='bus', i=0, aspect='polarity', ch=0, on=True) == (400, 'Input channels have no polarity link')


def test_links_travel_with_the_preset(url):
    exported = json.loads(call(url, '/preset.param')[1])
    assert exported['v'] == 5
    assert exported['links']['out'][0] == {'name': 'Woofers', 'mute': [0, 1, 2, 3], 'filters': [0, 1],
                                           'gain': [0, 1], 'delay': [], 'polarity': []}
    call(url, '/preset', {'pre': 3})
    assert state(url)['links']['out']['links'] == []
    assert call(url, '/matrix/import?preset=3', json.dumps(exported))[0] == 200
    assert [l['name'] for l in state(url)['links']['out']['links']] == ['Woofers', 'Tweeters']
    old = dict(exported, v=4)
    assert call(url, '/matrix/import?preset=3', json.dumps(old)) == (400, 'preset version too old')


def test_filter_file_import_numbers_a_taken_name(url):
    """The rules of test_filterfileimport.cpp: takenNamesAreNumbered(), numberedNamesFitAndLabelsStay()."""
    def imp(idx, name):
        text = 'aurora-filter 1\nfs 48000\nname %s\n' % name
        status, body = call(url, '/matrix/filterfile?ch=out&idx=%d&preset=0' % idx, text)
        assert status == 200, body
        return [c['name'] for c in json.loads(body)['outs']]
    call(url, '/matrix/clear?preset=0', {})
    assert imp(0, 'Woofer')[0] == imp(0, 'Woofer')[0] == 'Woofer'
    names = imp(3, 'woofer')
    assert (names[0], names[3]) == ('Woofer (1)', 'woofer (2)')
    assert imp(4, 'Woofer')[4] == 'Woofer (3)'
    assert imp(3, 'Woofer')[3] == 'woofer (2)'
    assert call(url, '/matrix', {'ch': 'out', 'idx': 0, 'name': 'Mid', 'preset': 0})[0] == 200
    assert imp(5, 'Woofer')[5] == 'Woofer (4)'
    assert imp(6, 'Woofer (2)')[6] == 'Woofer (5)'
    assert imp(7, 'Tweeter (2)')[7] == 'Tweeter (2)'
    call(url, '/matrix/clear?preset=0', {})
    for idx in range(3):
        names = imp(idx, 'Subwoofer links')
    assert names[:3] == ['Subwoofer li (1)', 'Subwoofer li (2)', 'Subwoofer li (3)']
    names = imp(5, 'Output 8')
    assert (names[5], names[7]) == ('Output 8 (2)', 'Output 8')


def test_filter_file_round_trip_and_plot(url):
    with open(EXAMPLE, encoding='utf-8') as f:
        text = f.read()
    assert call(url, '/matrix', {'ch': 'out', 'idx': 0, 'name': 'Woofer L1', 'preset': 0})[0] == 200
    status, body = call(url, '/matrix/filterfile?ch=out&idx=3&preset=0', text)
    assert status == 200
    out = json.loads(body)['outs'][3]
    assert out['name'] == 'Woofer L' and out['used'] == 9
    exported = call(url, '/matrix/filterfile?ch=out&idx=3')[1]
    ref = af.parse(text)
    again = af.parse(exported)
    assert [(b['type'], b['design'], b['params']) for b in again['blocks']] == \
        [(b['type'], b['design'], b['params']) for b in ref['blocks']]
    # the page's formula on /matrix/coeffs gives the reference response
    cf = json.loads(call(url, '/matrix/coeffs?ch=out&idx=3')[1])
    secs = [s for b in ref['blocks'] if not b['bypass'] for s in b['sections']]  # bypassed: not on the DSP
    for f in (50.0, 1000.0, 5000.0):
        w = 2 * math.pi * f / cf['fs']
        db = 0.0
        for b0, b1, b2, a1, a2 in cf['bq']:
            nr, ni = b0 + b1 * math.cos(w) + b2 * math.cos(2 * w), -b1 * math.sin(w) - b2 * math.sin(2 * w)
            dr, di = 1 - a1 * math.cos(w) - a2 * math.cos(2 * w), a1 * math.sin(w) + a2 * math.sin(2 * w)
            db += 10 * math.log10((nr * nr + ni * ni) / (dr * dr + di * di))
        assert abs(db - 20 * math.log10(abs(af.response(secs, f)))) < 0.05  # 8.24 truncation: about 0.01 dB near the 30 Hz high pass


def test_bad_filter_file_lists_errors(url):
    status, body = call(url, '/matrix/filterfile?ch=out&idx=0&preset=0', 'aurora-filter 1\nfs 44100\n')
    assert status == 400
    assert json.loads(body)['errors']


def test_filter_file_into_a_filter_only_input_channel_takes_slots_only(url):
    slots = ('aurora-filter 1\nfs 48000\nname Sub\nPEQ f=120 gain=-4 Q=2.5\n'
             '  0.9985462343948549 -1.9918756592939013 0.99357518797515521 -1.9918756592939013 0.99212142237001\n')
    status, body = call(url, '/matrix/filterfile?ch=bus&idx=2&preset=0', slots)
    assert status == 200, body
    bus = json.loads(body)['buses'][2]
    assert bus['name'] == 'Sub' and bus['used'] == 1
    status, body = call(url, '/matrix/filterfile?ch=bus&idx=2&preset=0', slots.replace('name Sub', 'gain 3 dB'))
    assert status == 400
    assert json.loads(body)['errors'] == ['line 3: this Input channel has no gain (only 0 dB)']


def test_preset_switch_keeps_edits(url):
    call(url, '/matrix', {'ch': 'out', 'idx': 6, 'name': 'Sub', 'preset': 0})
    assert call(url, '/preset', {'pre': 2})[0] == 200
    s = state(url)
    assert s['preset'] == 2 and s['outs'][6]['name'] == 'Output 7'
    call(url, '/preset', {'pre': 0})
    assert state(url)['outs'][6]['name'] == 'Sub'
    assert json.loads(call(url, '/preset')[1])['used'][2] is True


def test_preset_switch_takes_the_dip_of_a_preset_test_label(url):
    assert call(url, '/preset', {'pre': 0, 'dip': True})[0] == 200  # the Preset already playing
    assert call(url, '/preset', {'pre': 2, 'dip': True})[0] == 200
    assert state(url)['preset'] == 2
    assert call(url, '/preset', {'pre': 0, 'dip': 'yes'}) == (400, 'dip must be true or false')
    assert state(url)['preset'] == 2


def test_preset_export_imports_back(url):
    exported = call(url, '/preset.param')[1]
    call(url, '/preset', {'pre': 3})
    status, body = call(url, '/matrix/import?preset=3', exported)
    assert status == 200
    assert json.loads(body)['presetname'] == json.loads(exported).get('name', '')


def test_input_links_tick_copy_and_follow(url):
    call(url, '/matrix', {'ch': 'bus', 'idx': 0, 'gain': -3, 'slots': [{'type': 'peq', 'freq': 80, 'gain': -2}],
                          'preset': 0})
    call(url, '/matrix', {'ch': 'bus', 'idx': 1, 'gain': 4, 'preset': 0})
    assert link(url, side='bus', op='add')[0] == 200
    for aspect, ch in (('gain', 0), ('gain', 1), ('filters', 0), ('filters', 2)):
        assert link(url, side='bus', i=0, aspect=aspect, ch=ch, on=True)[0] == 200
    s = state(url)
    assert s['buses'][1]['gain'] == -3 and s['buses'][1]['used'] == 0  # copied from Input 1, gain only
    assert s['buses'][2]['slots'][0]['freq'] == 80  # Input 3 shares Input 1's filters
    cells = s['links']['bus']['links'][0]['cells']
    assert cells == {'mute': [False, False, 'n/a', 'n/a'], 'filters': [True, False, True, False],
                     'gain': [True, True, 'n/a', 'n/a']}
    # an edit on Input 3's filters goes to Input 1, a gain edit on Input 2 to Input 1
    call(url, '/matrix', {'ch': 'bus', 'idx': 2, 'slot': {'op': 'set', 'i': 0, 'freq': 90}, 'preset': 0})
    call(url, '/matrix', {'ch': 'bus', 'idx': 1, 'gain': -6, 'preset': 0})
    s = state(url)
    assert s['buses'][0]['slots'][0]['freq'] == 90 and s['buses'][0]['gain'] == -6
    assert s['buses'][3]['used'] == 0
    # a second Input Link sees Input 3 held
    assert link(url, side='bus', op='add')[0] == 200
    assert link(url, side='bus', i=1, aspect='filters', ch=2, on=True) == (400, 'Input 1.1 is in Input A for filters')
    assert state(url)['links']['bus']['links'][1]['cells']['filters'] == ['held by Input A', False,
                                                                         'held by Input A', False]
    assert link(url, side='bus', i=1, aspect='mute', ch=3, on=True) == (400, 'Input 2.1 has no mute')
    # deleting keeps the values
    assert link(url, side='bus', i=0, op='del')[0] == 200
    call(url, '/matrix', {'ch': 'bus', 'idx': 0, 'gain': 0, 'preset': 0})
    assert state(url)['buses'][1]['gain'] == -6


def test_cli_takes_up_to_four_input_channels():
    for n in (1, 2, 3, 4):
        assert matrixmock.parse_args(['--nbus', str(n)]).nbus == n
    assert matrixmock.parse_args([]).nbus == 4
    with pytest.raises(SystemExit):
        matrixmock.parse_args(['--nbus', '5'])
    m = matrixmock.matrix_from_args(matrixmock.parse_args(['--nbus', '3']))
    assert [b.get('after') for b in m.state()['buses']] == [None, None, 0]


def test_clear_resets_the_active_preset_only(url):
    call(url, '/mvol', {'vol': -12})
    call(url, '/preset', {'pre': 1})
    call(url, '/matrix', {'ch': 'out', 'idx': 0, 'name': 'Sub', 'preset': 1})
    call(url, '/preset', {'pre': 0})  # the demo Preset A: names, Links, Preset name
    assert call(url, '/matrix/clear?preset=1', '')[0] == 409
    assert call(url, '/matrix/clear', '')[0] == 400
    status, body = call(url, '/matrix/clear?preset=0', '')
    assert status == 200
    s = json.loads(body)
    assert s == matrixmock.Matrix().state() | {'preset': 0}
    assert s['presetname'] == '' and s['links']['out']['links'] == [] and s['outs'][0]['name'] == 'Output 1'
    assert json.loads(call(url, '/mvol')[1])['vol'] == -12
    call(url, '/preset', {'pre': 1})
    assert state(url)['outs'][0]['name'] == 'Sub'  # other Presets stay
