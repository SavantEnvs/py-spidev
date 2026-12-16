/*
 * spidev_selftest.c — functional known-answer tests for spidev_module.c (no upstream test suite
 * exists). Embeds CPython with the module linked in, against the loopback fake device in
 * fake_spi.c, and runs a Python script of assertions. Each test prints "ok <name>" or
 * "FAIL <name>: <error>"; mayhem/test.sh counts those lines against the expected total.
 */
#include <Python.h>
#include "fake_spi.h"

PyMODINIT_FUNC PyInit_spidev(void);

static const char *script =
"import spidev\n"
"tests = []\n"
"def t(f):\n"
"    tests.append(f)\n"
"    return f\n"
"def raises(exc, f, *a):\n"
"    try:\n"
"        f(*a)\n"
"    except exc:\n"
"        return\n"
"    raise AssertionError('expected %s' % exc.__name__)\n"
"def dev():\n"
"    d = spidev.SpiDev()\n"
"    d.open(0, 0)\n"
"    return d\n"
"@t\n"
"def open_defaults():\n"
"    d = dev()\n"
"    assert d.mode == 0, d.mode\n"
"    assert d.bits_per_word == 8, d.bits_per_word\n"
"    assert d.max_speed_hz == 500000, d.max_speed_hz\n"
"    assert d.fileno() >= 0\n"
"    d.close()\n"
"    assert d.fileno() == -1\n"
"@t\n"
"def mode_roundtrip():\n"
"    d = dev()\n"
"    for m in (3, 1, 2, 0):\n"
"        d.mode = m\n"
"        assert d.mode == m, (m, d.mode)\n"
"    raises(TypeError, setattr, d, 'mode', 4)\n"
"    raises(TypeError, setattr, d, 'mode', 'x')\n"
"@t\n"
"def flags_roundtrip():\n"
"    d = dev()\n"
"    for name in ('cshigh', 'lsbfirst', 'threewire', 'loop', 'no_cs'):\n"
"        setattr(d, name, True)\n"
"        assert getattr(d, name) is True, name\n"
"        setattr(d, name, False)\n"
"        assert getattr(d, name) is False, name\n"
"    d.cshigh = True\n"
"    d.mode = 1\n"
"    assert d.mode == 1 and d.cshigh is True\n"
"@t\n"
"def bits_and_speed():\n"
"    d = dev()\n"
"    d.bits_per_word = 16\n"
"    assert d.bits_per_word == 16\n"
"    raises(TypeError, setattr, d, 'bits_per_word', 7)\n"
"    raises(TypeError, setattr, d, 'bits_per_word', 33)\n"
"    d.max_speed_hz = 1000000\n"
"    assert d.max_speed_hz == 1000000\n"
"@t\n"
"def xfer_loopback():\n"
"    d = dev()\n"
"    assert d.xfer([1, 2, 3]) == [1, 2, 3]\n"
"    assert d.xfer([0x55]) == [0x55]\n"
"    assert d.xfer([9, 8, 7], 1000, 0, 8) == [9, 8, 7]\n"
"@t\n"
"def xfer2_loopback():\n"
"    d = dev()\n"
"    data = list(range(256)) * 4\n"
"    assert d.xfer2(data) == data\n"
"    assert d.xfer2([256 + 7, 1]) == [7, 1]\n"
"@t\n"
"def xfer3_blocks():\n"
"    d = dev()\n"
"    data = [i % 251 for i in range(10000)]\n"
"    r = d.xfer3(data)\n"
"    assert list(r) == data, len(r)\n"
"    assert list(d.xfer3(bytearray(b'abc'))) == [97, 98, 99]\n"
"@t\n"
"def readbytes_zero():\n"
"    d = dev()\n"
"    assert d.readbytes(5) == [0, 0, 0, 0, 0]\n"
"    assert d.readbytes(1) == [0]\n"
"@t\n"
"def writebytes_ok():\n"
"    d = dev()\n"
"    assert d.writebytes([1, 2, 3]) is None\n"
"    assert d.writebytes2(bytearray(10000)) is None\n"
"    assert d.writebytes2([1] * 5000) is None\n"
"@t\n"
"def writebytes_errors():\n"
"    d = dev()\n"
"    raises(TypeError, d.writebytes, 5)\n"
"    raises(TypeError, d.writebytes, None)\n"
"    raises(TypeError, d.writebytes, [])\n"
"    raises(TypeError, d.writebytes, ['a'])\n"
"    raises(OverflowError, d.writebytes, [0] * 4097)\n"
"    raises(OverflowError, d.xfer, [0] * 4097)\n"
"    raises(OverflowError, d.xfer2, [0] * 4097)\n"
"passed = 0\n"
"for f in tests:\n"
"    try:\n"
"        f()\n"
"        print('ok', f.__name__)\n"
"        passed += 1\n"
"    except BaseException as e:\n"
"        print('FAIL', f.__name__ + ':', repr(e))\n"
"print('selftest: %d/%d passed' % (passed, len(tests)))\n";

int main(void) {
  PyConfig cfg;
  PyConfig_InitIsolatedConfig(&cfg);
  cfg.write_bytecode = 0;
  cfg.site_import = 0;
  fake_spi_reset();
  if (PyImport_AppendInittab("spidev", PyInit_spidev) < 0) return 2;
  PyStatus st = Py_InitializeFromConfig(&cfg);
  PyConfig_Clear(&cfg);
  if (PyStatus_Exception(st)) Py_ExitStatusException(st);
  int rc = PyRun_SimpleString(script);
  Py_FinalizeEx();
  return rc ? 1 : 0;
}
