"""Tests for sigma2aurora: run the converter on committed SigmaStudio exports.

Run from anywhere: python -m pytest SOURCES/sigma2aurora/tests
"""
import json
import math
import os
import shutil
import subprocess
import sys

import xml.etree.ElementTree as ET

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
S2A_DIR = os.path.dirname(HERE)
SOURCES = os.path.dirname(S2A_DIR)
WEBAPP = os.path.join(SOURCES, 'WEBAPP')
SIGMASTUDIO = os.path.join(SOURCES, 'SIGMASTUDIO')


def convert(tmp_path, project):
    """Run sigma2aurora on a project in a scratch tree and return the plugin dir.

    The converter finds the web assets relative to its working directory and
    needs the (git-ignored, built) aurora.jgz, so the scratch tree mimics it.
    """
    web = tmp_path / 'WEBAPP'
    (web / 'js').mkdir(parents=True)
    (web / 'js' / 'aurora.jgz').write_bytes(b'')
    (web / 'css').mkdir()
    shutil.copy(os.path.join(WEBAPP, 'css', 'dark.css'), web / 'css')
    (web / 'plugins' / 'template').mkdir(parents=True)
    shutil.copy(os.path.join(WEBAPP, 'plugins', 'template', 'dsp.html'),
                web / 'plugins' / 'template')
    cwd = tmp_path / 'sigma2aurora'
    cwd.mkdir()
    shutil.copy(os.path.join(S2A_DIR, 'sigma2aurora.py'), cwd)
    out = tmp_path / 'out'
    xml = os.path.join(SIGMASTUDIO, project, project + '.xml')
    subprocess.run([sys.executable, '-I', 'sigma2aurora.py', xml, project,
                    '--version', 'v2.2.2', '--outputdir', str(out)],
                   cwd=cwd, check=True, capture_output=True)
    return out / project


def read_ini(plugin_dir):
    with open(plugin_dir / 'plugin.ini', encoding='utf8') as f:
        return json.load(f)


@pytest.fixture(scope='module')
def matrix(tmp_path_factory):
    plugin_dir = convert(tmp_path_factory.mktemp('matrix'), 'matrix')
    return plugin_dir, read_ini(plugin_dir)


def test_matrix_kind_and_counts(matrix):
    _, ini = matrix
    assert ini['kind'] == 'matrix'
    assert ini['nbus'] == 4
    assert len(ini['busgain']) == 2   # Input 3/4 have no gain block
    assert ini['nout'] == 8
    assert ini['nbiquad'] == 30
    assert ini['maxdly'] == 1920


def test_matrix_biquad_first_coefficient_addresses(matrix):
    # Addresses from SigmaStudio's matrix_IC_1_PARAM.h (B2 of the stage).
    # Layout: Channel-major, 30 stages per Channel; part _2 follows part _1
    # but is not adjacent in memory. Input 3/4 (BusChain3/4) follow Input 1/2.
    _, ini = matrix
    bus, out = ini['busbiquad'], ini['outbiquad']
    assert len(bus) == 4 * 30
    assert len(out) == 8 * 30
    assert bus[0] == 15548 and bus[1] == 15553   # Input 1 stage 0, 1
    assert bus[15] == 15698                      # BusChain1_2 stage 0
    assert bus[30] == 15623 and bus[45] == 15773  # Input 2, BusChain2_2
    assert bus[60] == 15848 and bus[75] == 15998  # Input 3, BusChain3_2
    assert bus[90] == 15923 and bus[105] == 16073  # Input 4, BusChain4_2
    assert out[0] == 16220 and out[14] == 16290  # OutChain1_1
    assert out[15] == 16820                      # OutChain1_2
    assert out[8 * 30 - 15] == 17270             # OutChain8_2 stage 0
    assert None not in bus and None not in out


def test_matrix_per_channel_addresses(matrix):
    _, ini = matrix
    assert ini['busgain'] == [15543, 15546]
    assert ini['outgain'][0] == 16189 and len(ini['outgain']) == 8
    assert ini['outpol'] == list(range(17484, 17492))
    assert ini['outdly'] == list(range(16212, 16220))
    assert ini['outroute'] == list(range(17476, 17484))


def test_matrix_keeps_existing_addresses(matrix):
    _, ini = matrix
    assert ini['ninputs'] == 2
    assert ini['master'] == 17421
    assert len(ini['spdifout']) == 14


def test_matrix_safeload_addresses(matrix):
    # data_SafeLoad (first of 5 words), address_SafeLoad
    _, ini = matrix
    assert ini['safeload'] == [15396, 15401]


def sumgain_8_24(xml_path):
    """Return the Plugin.SumGain word of a matrix export as a linear 8.24 value."""
    for module in ET.parse(xml_path).getroot().iter('Module'):
        if module.findtext('CellName') == 'Plugin.SumGain':
            data = module.findtext('Algorithm/ModuleParameter/Data')
            word = int.from_bytes(
                bytes(int(b, 16) for b in data.replace(',', ' ').split()),
                'big', signed=True)
            return word / (1 << 24)
    raise AssertionError('Plugin.SumGain not found')


def test_matrix_sumgain_is_minus_6_db():
    # The firmware never writes SumGain: the export value is what the DSP uses.
    # "Gain (no-slew)" is linear, so -6 typed in SigmaStudio means x(-6) = +15.6 dB inverted.
    gain = sumgain_8_24(os.path.join(SIGMASTUDIO, 'matrix', 'matrix.xml'))
    assert gain > 0, 'SumGain inverts polarity (linear value entered as dB?)'
    assert abs(20 * math.log10(gain) + 6) < 0.05, f'SumGain is {gain} linear'


def test_matrix_has_no_generated_dsp_html(matrix):
    plugin_dir, _ = matrix
    assert not (plugin_dir / 'dsp.html').exists()
    assert (plugin_dir / 'dsp.fw').exists()


@pytest.mark.parametrize('project', ['8channels', '4FIRs', 'HomeCinema71'])
def test_existing_plugins_unchanged(tmp_path, project):
    plugin_dir = convert(tmp_path, project)
    with open(os.path.join(HERE, 'reference', project + '.plugin.ini'),
              encoding='utf8') as f:
        expected = f.read()
    with open(plugin_dir / 'plugin.ini', encoding='utf8') as f:
        assert f.read() == expected
