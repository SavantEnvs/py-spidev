/*
 * fuzz_spidev.c — libFuzzer harness for the spidev CPython extension (spidev_module.c).
 *
 * The module's untrusted input is the Python arguments its SpiDev methods receive. CPython is
 * embedded once (isolated config); spidev_module.c is linked in statically and registered with
 * PyImport_AppendInittab. Each input builds a fresh SpiDev, optionally opens it (open(bus, dev),
 * redirected to a loopback fake by fake_spi.c), and decodes the bytes into a sequence of calls:
 * writebytes, writebytes2, xfer, xfer2, xfer3, readbytes, fileno, and get/set of every property,
 * with arguments of many Python types (ints in and out of range, None, bytes, bytearray, list,
 * tuple, memoryview, str, float, mixed lists) and lengths around the module's 4096-byte buffers.
 *
 * State: the interpreter and the imported module persist (read-only for this harness); the fake
 * device state is reset per input and the SpiDev object is created and destroyed per input, so
 * every input's result depends only on that input.
 */
#include <Python.h>
#include <stdint.h>
#include <string.h>
#include "../fake_spi.h"

PyMODINIT_FUNC PyInit_spidev(void);

static PyObject *SpiDevType;

typedef struct {
  const uint8_t *p;
  size_t n;
} Src;

static uint8_t u8(Src *s) {
  if (!s->n) return 0;
  s->n--;
  return *s->p++;
}
static uint16_t u16(Src *s) { return (uint16_t)(u8(s) | (u8(s) << 8)); }
static uint32_t u32(Src *s) { return (uint32_t)u16(s) | ((uint32_t)u16(s) << 16); }
static uint64_t u64(Src *s) { return (uint64_t)u32(s) | ((uint64_t)u32(s) << 32); }

/* Upper bound for fuzzer-chosen (non-special) lengths. writebytes uses a smaller one: upstream leaks
 * its argument on every error return (len 0, len > 4096, a non-int element), so long lists there
 * pile up and push a long run into libFuzzer's RSS limit without reaching any new code. */
static Py_ssize_t len_cap = 70001;

static Py_ssize_t length(Src *s) {
  static const Py_ssize_t special[] = {0, 1, 2, 31, 32, 33, 255, 256, 511, 512, 513, 4095,
                                       4096, 4097, 8192, 65535, 65536, 65537, 70000};
  uint8_t sel = u8(s);
  if (sel < 128) return sel & 63;
  if (sel < 192) {
    Py_ssize_t v = special[sel % (sizeof(special) / sizeof(special[0]))];
    return v > len_cap ? v % len_cap : v;
  }
  return u16(s) % len_cap;
}

/* A Python int: small, byte range, signed, or huge. */
static PyObject *make_int(Src *s) {
  switch (u8(s) % 6) {
  case 0: return PyLong_FromLong(u8(s));
  case 1: return PyLong_FromLong((int8_t)u8(s));
  case 2: return PyLong_FromLong((int32_t)u32(s));
  case 3: return PyLong_FromUnsignedLongLong(u64(s));
  case 4: return PyLong_FromLongLong((int64_t)u64(s));
  default: {
    PyObject *a = PyLong_FromUnsignedLongLong(u64(s));
    PyObject *sh = PyLong_FromLong(64 + (u8(s) & 63));
    PyObject *r = (a && sh) ? PyNumber_Lshift(a, sh) : NULL;
    Py_XDECREF(a);
    Py_XDECREF(sh);
    return r;
  }
  }
}

static PyObject *make_bytes(Src *s, Py_ssize_t len) {
  PyObject *b = PyBytes_FromStringAndSize(NULL, len);
  if (!b) return NULL;
  char *d = PyBytes_AS_STRING(b);
  for (Py_ssize_t i = 0; i < len; i++) d[i] = s->n ? (char)u8(s) : (char)i;
  return b;
}

/* A list/tuple of length len; elements are byte values unless `mixed`. */
static PyObject *make_seq(Src *s, Py_ssize_t len, int tuple, int mixed) {
  PyObject *o = tuple ? PyTuple_New(len) : PyList_New(len);
  if (!o) return NULL;
  for (Py_ssize_t i = 0; i < len; i++) {
    PyObject *v;
    if (!mixed) {
      v = PyLong_FromLong(s->n ? u8(s) : (long)(i & 0xff));
    } else {
      switch (s->n ? u8(s) % 6 : 0) {
      case 0: v = PyLong_FromLong(i & 0xff); break;
      case 1: v = make_int(s); break;
      case 2: v = Py_NewRef(Py_None); break;
      case 3: v = PyFloat_FromDouble((double)u8(s)); break;
      case 4: v = PyBytes_FromStringAndSize("\x01", 1); break;
      default: v = Py_NewRef(u8(s) & 1 ? Py_True : Py_False); break;
      }
    }
    if (!v) {
      Py_DECREF(o);
      return NULL;
    }
    if (tuple) PyTuple_SET_ITEM(o, i, v);
    else PyList_SET_ITEM(o, i, v);
  }
  return o;
}

static PyObject *make_value(Src *s) {
  switch (u8(s) % 11) {
  case 0: return make_int(s);
  case 1: return Py_NewRef(Py_None);
  case 2: return make_bytes(s, length(s));
  case 3: {
    PyObject *b = make_bytes(s, length(s));
    PyObject *r = b ? PyByteArray_FromObject(b) : NULL;
    Py_XDECREF(b);
    return r;
  }
  case 4: return make_seq(s, length(s), 0, 0);
  case 5: return make_seq(s, length(s), 1, 0);
  case 6: {
    Py_ssize_t len = length(s);
    PyObject *b = make_bytes(s, len);
    PyObject *r = b ? PyUnicode_DecodeLatin1(PyBytes_AS_STRING(b), len, NULL) : NULL;
    Py_XDECREF(b);
    return r;
  }
  case 7: {
    PyObject *b = make_bytes(s, length(s));
    PyObject *ba = b ? PyByteArray_FromObject(b) : NULL;
    PyObject *r = ba ? PyMemoryView_FromObject(ba) : NULL;
    Py_XDECREF(b);
    Py_XDECREF(ba);
    return r;
  }
  case 8: return make_seq(s, length(s), 0, 1);
  case 9: return PyFloat_FromDouble((double)(int32_t)u32(s));
  default: return Py_NewRef(u8(s) & 1 ? Py_True : Py_False);
  }
}

static const char *const props[] = {"mode", "bits_per_word", "max_speed_hz", "cshigh",
                                    "lsbfirst", "threewire", "loop", "no_cs", "read0",
                                    "mosi_idle_low"};

/* xfer/xfer2/xfer3 take "O|IHB": the data plus optional speed_hz, delay_usecs, bits_per_word. */
static PyObject *xfer_args(Src *s) {
  PyObject *data = make_value(s);
  if (!data) return NULL;
  uint8_t extra = u8(s) % 4;
  PyObject *t = PyTuple_New(1 + extra);
  if (!t) {
    Py_DECREF(data);
    return NULL;
  }
  PyTuple_SET_ITEM(t, 0, data);
  for (int i = 1; i <= extra; i++) {
    PyObject *v = (u8(s) & 7) ? PyLong_FromUnsignedLong(i == 1 ? u32(s) : i == 2 ? u16(s) : u8(s))
                              : make_value(s);
    if (!v) {
      Py_DECREF(t);
      return NULL;
    }
    PyTuple_SET_ITEM(t, i, v);
  }
  return t;
}

static void call(PyObject *dev, const char *name, PyObject *args) {
  if (!args) {
    PyErr_Clear();
    return;
  }
  PyObject *m = PyObject_GetAttrString(dev, name);
  PyObject *r = m ? PyObject_Call(m, args, NULL) : NULL;
  Py_XDECREF(r);
  Py_XDECREF(m);
  Py_DECREF(args);
  PyErr_Clear();
}

static PyObject *one(PyObject *v) {
  if (!v) return NULL;
  PyObject *t = PyTuple_Pack(1, v);
  Py_DECREF(v);
  return t;
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
  (void)argc;
  (void)argv;
  PyConfig cfg;
  PyConfig_InitIsolatedConfig(&cfg);
  cfg.install_signal_handlers = 0;
  cfg.write_bytecode = 0;
  cfg.site_import = 0;
  if (PyImport_AppendInittab("spidev", PyInit_spidev) < 0) abort();
  PyStatus st = Py_InitializeFromConfig(&cfg);
  PyConfig_Clear(&cfg);
  if (PyStatus_Exception(st)) Py_ExitStatusException(st);
  PyObject *mod = PyImport_ImportModule("spidev");
  if (!mod) {
    PyErr_Print();
    abort();
  }
  SpiDevType = PyObject_GetAttrString(mod, "SpiDev");
  Py_DECREF(mod);
  if (!SpiDevType) {
    PyErr_Print();
    abort();
  }
  return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  Src s = {data, size};
  fake_spi_reset();
  PyObject *dev = PyObject_CallNoArgs(SpiDevType);
  if (!dev) {
    PyErr_Clear();
    return 0;
  }
  if (u8(&s) & 1) /* open(0, 0) -> /dev/spidev0.0 -> the loopback fake */
    call(dev, "open", Py_BuildValue("(ii)", 0, 0));
  for (int ops = 0; s.n && ops < 32; ops++) {
    uint8_t op = u8(&s);
    switch (op % 10) {
    case 0:
      len_cap = 4200;
      call(dev, "writebytes", one(make_value(&s)));
      len_cap = 70001;
      break;
    case 1: call(dev, "writebytes2", one(make_value(&s))); break;
    case 2: call(dev, "xfer", xfer_args(&s)); break;
    case 3: call(dev, "xfer2", xfer_args(&s)); break;
    case 4: call(dev, "xfer3", xfer_args(&s)); break;
    case 5: call(dev, "readbytes", one((u8(&s) & 3) ? PyLong_FromLong((int32_t)(u16(&s) % 9000) - 100)
                                                     : make_value(&s))); break;
    case 6: call(dev, "fileno", PyTuple_New(0)); break;
    case 7: { /* get a property */
      PyObject *v = PyObject_GetAttrString(dev, props[u8(&s) % 10]);
      Py_XDECREF(v);
      PyErr_Clear();
      break;
    }
    default: { /* set a property, or delete it (setter gets NULL) */
      const char *name = props[u8(&s) % 10];
      PyObject *v = (op & 0x80) ? NULL : make_value(&s);
      if (!(op & 0x80) && !v) {
        PyErr_Clear();
        break;
      }
      PyObject_SetAttrString(dev, name, v);
      Py_XDECREF(v);
      PyErr_Clear();
      break;
    }
    }
  }
  call(dev, "close", PyTuple_New(0));
  Py_DECREF(dev);
  PyErr_Clear();
  return 0;
}
