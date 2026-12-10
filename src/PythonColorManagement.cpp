#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include "ColorManagement.h"
#include "ColorVision.h"
#include "NativeColorSamples.h"
#include "NativeLayerConversion.h"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace iiColorManager;
namespace {
// Owns new Python references; all input mappings and their values are borrowed.
struct PyDeleter { void operator()(PyObject* p) const { Py_XDECREF(p); } };
using PyRef = std::unique_ptr<PyObject, PyDeleter>;
[[noreturn]] void bad(const std::string& message) { throw std::invalid_argument(message); }
PyObject* field(PyObject* mapping, const char* name, bool required = false) {
    if (!mapping || !PyDict_Check(mapping)) bad("Expected a dictionary");
    auto* value = PyDict_GetItemString(mapping, name);
    if (!value && required) bad(std::string("Missing field: ") + name);
    return value;
}
std::string stringValue(PyObject* value, const char* label) {
    if (!value || !PyUnicode_Check(value)) bad(std::string(label) + " must be a string");
    Py_ssize_t length = 0;
    auto* text = PyUnicode_AsUTF8AndSize(value, &length);
    if (!text) bad(std::string("Invalid string: ") + label);
    return {text, static_cast<std::size_t>(length)};
}
std::string stringField(PyObject* mapping, const char* key, const std::string& fallback = {}) {
    auto* v = field(mapping, key);
    return v ? stringValue(v, key) : fallback;
}
double number(PyObject* value) {
    double result = PyFloat_AsDouble(value);
    if (PyErr_Occurred()) bad("Expected a number");
    return result;
}
unsigned integer(PyObject* value, const char* label) {
    if (!value) bad(std::string("Missing integer: ") + label);
    auto result = PyLong_AsUnsignedLong(value);
    if (PyErr_Occurred() || result > std::numeric_limits<unsigned>::max()) bad(std::string("Invalid integer: ") + label);
    return static_cast<unsigned>(result);
}
bool boolean(PyObject* value, bool fallback = false) {
    if (!value) return fallback;
    int result = PyObject_IsTrue(value);
    if (result < 0) bad("Invalid boolean");
    return result != 0;
}
PyRef sequence(PyObject* value, const char* label) {
    PyRef result(PySequence_Fast(value, label));
    if (!result) bad(label);
    return result;
}
ProfileData readProfile(PyObject* value) {
    if (!value || value == Py_None) return {};
    ProfileData result;
    result.id = stringField(value, "id");
    auto* bytes = field(value, "bytes");
    if (!bytes) return result;
    if (!PyBytes_Check(bytes)) bad("Profile bytes must be bytes");
    auto* begin = reinterpret_cast<const std::uint8_t*>(PyBytes_AS_STRING(bytes));
    result.bytes.assign(begin, begin + PyBytes_GET_SIZE(bytes));
    return result;
}
DocumentColorMode readMode(const std::string& mode) {
    if (mode == "bitmap") return DocumentColorMode::Bitmap;
    if (mode == "gray") return DocumentColorMode::Gray;
    if (mode == "duotone") return DocumentColorMode::Duotone;
    if (mode == "indexed") return DocumentColorMode::Indexed;
    if (mode == "rgb") return DocumentColorMode::Rgb;
    if (mode == "cmyk") return DocumentColorMode::Cmyk;
    if (mode == "lab") return DocumentColorMode::Lab;
    if (mode == "multichannel") return DocumentColorMode::Multichannel;
    bad("Unknown document color mode");
}
const char* modeName(DocumentColorMode mode) {
    switch (mode) {
    case DocumentColorMode::Bitmap: return "bitmap"; case DocumentColorMode::Gray: return "gray";
    case DocumentColorMode::Duotone: return "duotone"; case DocumentColorMode::Indexed: return "indexed";
    case DocumentColorMode::Rgb: return "rgb"; case DocumentColorMode::Cmyk: return "cmyk";
    case DocumentColorMode::Lab: return "lab"; case DocumentColorMode::Multichannel: return "multichannel";
    }
    bad("Unknown document color mode");
}
RenderingIntent readIntent(PyObject* value) {
    if (!value) return RenderingIntent::RelativeColorimetric;
    auto text = stringValue(value, "intent");
    if (text == "perceptual") return RenderingIntent::Perceptual;
    if (text == "relative") return RenderingIntent::RelativeColorimetric;
    if (text == "saturation") return RenderingIntent::Saturation;
    if (text == "absolute") return RenderingIntent::AbsoluteColorimetric;
    bad("Unknown rendering intent");
}
const char* intentName(RenderingIntent intent) {
    switch (intent) {
    case RenderingIntent::Perceptual: return "perceptual";
    case RenderingIntent::RelativeColorimetric: return "relative";
    case RenderingIntent::Saturation: return "saturation";
    case RenderingIntent::AbsoluteColorimetric: return "absolute";
    }
    bad("Unknown rendering intent");
}
std::vector<double> readNumbers(PyObject* value) {
    if (!value) return {};
    auto values = sequence(value, "Expected a sequence of numbers");
    std::vector<double> result;
    const auto n = PySequence_Fast_GET_SIZE(values.get());
    result.reserve(static_cast<std::size_t>(n));
    for (Py_ssize_t i = 0; i < n; ++i) result.push_back(number(PySequence_Fast_GET_ITEM(values.get(), i)));
    return result;
}
std::array<double, 3> readTriple(PyObject* value) {
    auto values = readNumbers(value);
    if (values.size() != 3) bad("Expected exactly three color components");
    return {values[0], values[1], values[2]};
}
std::vector<Ink> readInks(PyObject* value) {
    std::vector<Ink> result;
    if (!value) return result;
    auto inks = sequence(value, "Expected a sequence of inks");
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(inks.get()); ++i) {
        auto* item = PySequence_Fast_GET_ITEM(inks.get(), i);
        Ink ink;
        ink.name = stringField(item, "name");
        ink.lab = readTriple(field(item, "lab", true));
        auto curve = sequence(field(item, "curve", true), "Expected an ink curve");
        for (Py_ssize_t j = 0; j < PySequence_Fast_GET_SIZE(curve.get()); ++j) {
            auto pair = readNumbers(PySequence_Fast_GET_ITEM(curve.get(), j));
            if (pair.size() != 2) bad("Curve points need two values");
            ink.curve.push_back({pair[0], pair[1]});
        }
        result.push_back(std::move(ink));
    }
    return result;
}
std::vector<std::array<double, 3>> readPalette(PyObject* value) {
    std::vector<std::array<double, 3>> result;
    if (!value) return result;
    auto colors = sequence(value, "Expected a palette");
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(colors.get()); ++i) result.push_back(readTriple(PySequence_Fast_GET_ITEM(colors.get(), i)));
    return result;
}
ColorImage readImage(PyObject* value) {
    ColorImage image;
    image.width = integer(field(value, "width", true), "width");
    image.height = integer(field(value, "height", true), "height");
    image.mode = readMode(stringField(value, "mode", "rgb"));
    image.channels = integer(field(value, "channels", true), "channels");
    image.samples = readNumbers(field(value, "samples", true));
    image.alpha = readNumbers(field(value, "alpha"));
    image.palette = readPalette(field(value, "palette"));
    image.inks = readInks(field(value, "inks"));
    return image;
}
DocumentColorPolicy readPolicy(PyObject* value) {
    if (!value || value == Py_None) return {};
    return {stringField(value, "profile_id"), readIntent(field(value, "intent")), boolean(field(value, "black_point_compensation"))};
}
ColorDocument readDocument(PyObject* value) {
    return {readImage(field(value, "image", true)), readPolicy(field(value, "policy"))};
}
void set(PyObject* dict, const char* key, PyObject* owned) {
    PyRef value(owned);
    if (!value || PyDict_SetItemString(dict, key, value.get()) < 0) throw std::runtime_error("Python allocation failed");
}
PyObject* pyString(const std::string& s) { return PyUnicode_FromStringAndSize(s.data(), static_cast<Py_ssize_t>(s.size())); }
PyObject* pyNumbers(const std::vector<double>& values) {
    PyRef result(PyList_New(static_cast<Py_ssize_t>(values.size())));
    if (!result) throw std::runtime_error("Python allocation failed");
    for (std::size_t i = 0; i < values.size(); ++i) {
        auto* item = PyFloat_FromDouble(values[i]);
        if (!item) throw std::runtime_error("Python allocation failed");
        PyList_SET_ITEM(result.get(), static_cast<Py_ssize_t>(i), item);
    }
    return result.release();
}
PyObject* pyTriple(const std::array<double, 3>& value) { return pyNumbers({value[0], value[1], value[2]}); }
PyObject* pyProfile(const ProfileData& profile) {
    PyRef result(PyDict_New());
    set(result.get(), "id", pyString(profile.id));
    set(result.get(), "bytes", PyBytes_FromStringAndSize(reinterpret_cast<const char*>(profile.bytes.data()), static_cast<Py_ssize_t>(profile.bytes.size())));
    return result.release();
}
PyObject* pyDescriptor(const ColorProfileDescriptor& d) {
    PyRef result(PyDict_New());
    set(result.get(), "id", pyString(d.id)); set(result.get(), "description", pyString(d.description));
    set(result.get(), "color_space", pyString(d.colorSpace)); set(result.get(), "connection_space", pyString(d.connectionSpace));
    set(result.get(), "device_class", pyString(d.deviceClass)); set(result.get(), "version", PyFloat_FromDouble(d.version));
    set(result.get(), "channels", PyLong_FromUnsignedLong(d.channels));
    return result.release();
}
PyObject* pyImage(const ColorImage& image) {
    PyRef result(PyDict_New());
    set(result.get(), "width", PyLong_FromUnsignedLong(image.width)); set(result.get(), "height", PyLong_FromUnsignedLong(image.height));
    set(result.get(), "mode", PyUnicode_FromString(modeName(image.mode))); set(result.get(), "channels", PyLong_FromUnsignedLong(image.channels));
    set(result.get(), "samples", pyNumbers(image.samples)); set(result.get(), "alpha", pyNumbers(image.alpha));
    PyRef palette(PyList_New(0));
    for (auto& color : image.palette) { PyRef item(pyTriple(color)); if (PyList_Append(palette.get(), item.get()) < 0) throw std::runtime_error("Python allocation failed"); }
    set(result.get(), "palette", palette.release());
    PyRef inks(PyList_New(0));
    for (auto& ink : image.inks) {
        PyRef item(PyDict_New()); set(item.get(), "name", pyString(ink.name)); set(item.get(), "lab", pyTriple(ink.lab));
        PyRef points(PyList_New(0));
        for (auto& point : ink.curve) { PyRef pair(pyNumbers({point.input, point.output})); if (PyList_Append(points.get(), pair.get()) < 0) throw std::runtime_error("Python allocation failed"); }
        set(item.get(), "curve", points.release());
        if (PyList_Append(inks.get(), item.get()) < 0) throw std::runtime_error("Python allocation failed");
    }
    set(result.get(), "inks", inks.release());
    return result.release();
}
PyObject* pyDocument(const ColorDocument& document) {
    PyRef result(PyDict_New()), policy(PyDict_New());
    set(policy.get(), "profile_id", pyString(document.policy.profileId));
    set(policy.get(), "intent", PyUnicode_FromString(intentName(document.policy.intent)));
    set(policy.get(), "black_point_compensation", PyBool_FromLong(document.policy.blackPointCompensation));
    set(result.get(), "image", pyImage(document.image)); set(result.get(), "policy", policy.release());
    return result.release();
}
template<class T> T checked(ColorResult<T> result) {
    if (!result) bad(result.error().message);
    return std::move(*result);
}
ProofRequest readProof(PyObject* request) {
    return {readImage(field(request, "image", true)), readProfile(field(request, "source_profile", true)),
        readProfile(field(request, "display_profile", true)), readProfile(field(request, "proof_profile", true)),
        readIntent(field(request, "intent")), readIntent(field(request, "proof_intent")), boolean(field(request, "black_point_compensation"))};
}
// Exactly one Python dispatch function invokes the selected value-oriented object.
PyObject* execute(PyObject*, PyObject* args) {
    const char* operation = nullptr;
    PyObject* request = nullptr;
    if (!PyArg_ParseTuple(args, "sO", &operation, &request)) return nullptr;
    try {
        const std::string op(operation);
        if (op == "parse") return pyDescriptor(checked(IccProfileParser{}.execute(readProfile(request))));
        if (op == "builtin_profile") {
            const auto kind=stringField(request,"kind");BuiltinProfileRequest input;
            if (kind=="srgb") input.kind=BuiltinProfileKind::Srgb;
            else if (kind=="linear_srgb") input.kind=BuiltinProfileKind::LinearSrgb;
            else if (kind=="lab_d50") input.kind=BuiltinProfileKind::LabD50;
            else if (kind=="gray_gamma") input.kind=BuiltinProfileKind::GrayGamma;
            else bad("Unknown built-in profile kind");
            input.id=stringField(request,"id");
            if (auto* gamma=field(request,"gray_gamma")) input.grayGamma=number(gamma);
            input.maximumBytes=integer(field(request,"maximum_bytes",true),"maximum_bytes");
            return pyProfile(checked(BuiltinColorProfileFactory{}.execute(input)));
        }
        if (op == "catalog") {
            CatalogRequest input;
            auto action = stringField(request, "action", "list");
            if (action == "list") input.action = CatalogAction::List;
            else if (action == "find") input.action = CatalogAction::Find;
            else if (action == "upsert") input.action = CatalogAction::Upsert;
            else if (action == "remove") input.action = CatalogAction::Remove;
            else bad("Unknown catalog action");
            input.profile = readProfile(field(request, "profile")); input.id = stringField(request, "id");
            if (auto* entries = field(request, "entries")) {
                auto values = sequence(entries, "Expected catalog entries");
                for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(values.get()); ++i)
                    input.entries.push_back({readProfile(field(PySequence_Fast_GET_ITEM(values.get(), i), "profile", true)), {}});
            }
            auto output = checked(ColorProfileCatalog{}.execute(input));
            PyRef result(PyList_New(0));
            for (auto& entry : output.entries) {
                PyRef item(PyDict_New()); set(item.get(), "profile", pyProfile(entry.profile)); set(item.get(), "descriptor", pyDescriptor(entry.descriptor));
                if (PyList_Append(result.get(), item.get()) < 0) throw std::runtime_error("Python allocation failed");
            }
            return result.release();
        }
        if (op == "assign") return pyDocument(checked(ProfileAssignment{}.execute({readDocument(field(request, "document", true)), readProfile(field(request, "profile", true))})));
        if (op == "transform") {
            IccTransformRequest input{readImage(field(request, "image", true)), readProfile(field(request, "source_profile", true)),
                readProfile(field(request, "destination_profile", true)), readMode(stringField(request, "destination_mode", "rgb")),
                readIntent(field(request, "intent")), boolean(field(request, "black_point_compensation"))};
            auto output=boolean(field(request,"extended_range"))
                ? IccExtendedColorTransform{}.execute({std::move(input)}) : IccColorTransform{}.execute(input);
            return pyImage(checked(std::move(output)));
        }
        if (op == "convert") {
            ColorModeRequest input{readDocument(field(request, "document", true)), readProfile(field(request, "source_profile")),
                readProfile(field(request, "destination_profile")), readMode(stringField(request, "destination_mode", "rgb"))};
            input.palette = readPalette(field(request, "palette")); input.inks = readInks(field(request, "inks"));
            if (auto* channels = field(request, "destination_channels")) input.destinationChannels = integer(channels, "destination_channels");
            if (auto* threshold = field(request, "bitmap_threshold")) input.bitmapThreshold = number(threshold);
            return pyDocument(checked(DocumentColorModeConverter{}.execute(input)));
        }
        if (op == "process_to_spot") {
            const auto maximumPixels=integer(field(request,"maximum_pixels",true),"maximum_pixels");
            const auto maximumBytes=integer(field(request,"maximum_bytes",true),"maximum_bytes");
            auto* raw=field(request,"image",true);
            auto values=sequence(field(raw,"samples",true),"Expected image samples");
            auto* rawAlpha=field(raw,"alpha");
            auto alpha=rawAlpha ? sequence(rawAlpha,"Expected alpha samples") : PyRef{};
            const auto sampleCount=PySequence_Fast_GET_SIZE(values.get());
            const auto alphaCount=alpha ? PySequence_Fast_GET_SIZE(alpha.get()) : 0;
            if (sampleCount<0 || alphaCount<0 || std::size_t(sampleCount)>maximumBytes/sizeof(double) ||
                std::size_t(alphaCount)>maximumBytes/sizeof(double)-std::size_t(sampleCount))
                bad("Spot separation input exceeds its byte limit");
            auto image=readImage(raw);auto inks=readInks(field(request,"inks",true));
            return pyImage(checked(ProcessToSpotChannels{}.execute({&image,inks,maximumPixels,maximumBytes})));
        }
        if (op == "native_samples") {
            const auto action=stringField(request,"action");
            const auto maxPixels=integer(field(request,"maximum_pixels",true),"maximum_pixels");
            const auto maxBytes=integer(field(request,"maximum_bytes",true),"maximum_bytes");
            if (!maxPixels || !maxBytes) bad("Native sample limits must be positive");
            const auto depthValue=integer(field(request,"depth",true),"depth");
            if (depthValue!=8 && depthValue!=16 && depthValue!=32) bad("Unsupported native sample depth");
            const auto depth=static_cast<NativeSampleDepth>(depthValue);
            if (action=="decode") {
                auto* data=field(request,"bytes",true);
                if (!PyBytes_Check(data) || static_cast<std::size_t>(PyBytes_GET_SIZE(data))>maxBytes)
                    bad("Native bytes exceed the input budget");
                const auto* begin=reinterpret_cast<const std::uint8_t*>(PyBytes_AS_STRING(data));
                NativeColorSamples native{integer(field(request,"width",true),"width"),
                    integer(field(request,"height",true),"height"),readMode(stringField(request,"mode")),
                    depth,boolean(field(request,"alpha")),{begin,begin+PyBytes_GET_SIZE(data)}};
                auto result=checked(NativeColorSampleCodec{}.execute({NativeSampleAction::Decode,&native,nullptr,
                    depth,false,maxPixels,maxBytes}));
                return pyImage(*result.image);
            }
            if (action=="encode") {
                auto* value=field(request,"image",true);
                auto samples=sequence(field(value,"samples",true),"Expected image samples");
                const auto count=PySequence_Fast_GET_SIZE(samples.get());
                auto* rawAlpha=field(value,"alpha");
                auto alpha=rawAlpha ? sequence(rawAlpha,"Expected alpha samples") : PyRef{};
                const auto alphaCount=alpha ? PySequence_Fast_GET_SIZE(alpha.get()) : 0;
                if (count<0 || alphaCount<0 || std::size_t(count)>maxBytes/sizeof(double) ||
                    std::size_t(alphaCount)>maxBytes/sizeof(double)-std::size_t(count))
                    bad("Native image samples exceed the input budget");
                for (const auto* name:{"palette","inks"}) if (auto* extra=field(value,name)) {
                    auto entries=sequence(extra,"Expected an empty color metadata sequence");
                    if (PySequence_Fast_GET_SIZE(entries.get())) bad("Native samples cannot encode palette or ink metadata");
                }
                auto image=readImage(value);
                auto result=checked(NativeColorSampleCodec{}.execute({NativeSampleAction::Encode,nullptr,&image,
                    depth,boolean(field(request,"alpha")),maxPixels,maxBytes}));
                const auto& native=*result.native;PyRef output(PyDict_New());
                if (!output) throw std::runtime_error("Python allocation failed");
                set(output.get(),"width",PyLong_FromUnsignedLong(native.width));
                set(output.get(),"height",PyLong_FromUnsignedLong(native.height));
                set(output.get(),"mode",PyUnicode_FromString(modeName(native.mode)));
                set(output.get(),"depth",PyLong_FromUnsignedLong(static_cast<unsigned>(native.depth)));
                set(output.get(),"alpha",PyBool_FromLong(native.alpha));
                set(output.get(),"bytes",PyBytes_FromStringAndSize(reinterpret_cast<const char*>(native.bytes.data()),
                    static_cast<Py_ssize_t>(native.bytes.size())));
                return output.release();
            }
            bad("Unknown native sample action");
        }
        if (op == "convert_native_layers") {
            const auto maxLayers=integer(field(request,"maximum_layers",true),"maximum_layers");
            const auto maxPixels=integer(field(request,"maximum_pixels",true),"maximum_pixels");
            const auto maxBytes=integer(field(request,"maximum_bytes",true),"maximum_bytes");
            if (!maxLayers || !maxPixels || !maxBytes) bad("Native layer limits must be positive");
            const auto depth=[](PyObject* value,const char* label) {
                const auto bits=integer(value,label);
                if (bits!=8 && bits!=16 && bits!=32) bad("Unsupported native sample depth");
                return static_cast<NativeSampleDepth>(bits);
            };
            const auto sourceMode=readMode(stringField(request,"source_mode"));
            const auto destinationMode=readMode(stringField(request,"destination_mode"));
            const auto sourceDepth=depth(field(request,"source_depth",true),"source_depth");
            const auto destinationDepth=depth(field(request,"destination_depth",true),"destination_depth");
            auto entries=sequence(field(request,"layers",true),"Expected native layers");
            const auto count=PySequence_Fast_GET_SIZE(entries.get());
            if (count<0 || static_cast<std::size_t>(count)>maxLayers) bad("Too many native layers");
            if (static_cast<std::size_t>(count)>maxBytes/sizeof(NativeColorLayer))
                bad("Native layer metadata exceeds the memory budget");
            std::size_t inputBytes=0;
            const auto charge=[&](std::size_t amount) {
                if (inputBytes>maxBytes || amount>maxBytes-inputBytes) bad("Native inputs exceed the memory budget");
                inputBytes+=amount;
            };
            charge(static_cast<std::size_t>(count)*sizeof(NativeColorLayer));
            std::vector<NativeColorLayer> layers;layers.reserve(static_cast<std::size_t>(count));
            for (Py_ssize_t i=0;i<count;++i) {
                auto* entry=PySequence_Fast_GET_ITEM(entries.get(),i);
                auto id=stringField(entry,"id");charge(id.size());auto* data=field(entry,"bytes",true);
                if (!PyBytes_Check(data)) bad("Native layer bytes must be bytes");
                const auto size=static_cast<std::size_t>(PyBytes_GET_SIZE(data));charge(size);
                const auto* begin=reinterpret_cast<const std::uint8_t*>(PyBytes_AS_STRING(data));
                NativeColorSamples native{integer(field(entry,"width",true),"width"),
                    integer(field(entry,"height",true),"height"),sourceMode,sourceDepth,
                    boolean(field(entry,"alpha")),{begin,begin+size}};
                layers.push_back({std::move(id),std::move(native)});
            }
            auto* source=field(request,"source_profile"),*destination=field(request,"destination_profile");
            const auto profile=[&](PyObject* value) {
                if (!value || value==Py_None) return ProfileData{};
                auto* bytes=field(value,"bytes");
                if (bytes) {if (!PyBytes_Check(bytes)) bad("Profile bytes must be bytes");charge(PyBytes_GET_SIZE(bytes));}
                auto result=readProfile(value);charge(result.id.size());return result;
            };
            auto sourceProfile=profile(source),destinationProfile=profile(destination);
            const auto working=(maxBytes-inputBytes)/2;
            if (!working) bad("Native conversion has no working memory budget");
            auto result=checked(convertNativeLayers({layers,sourceMode,sourceDepth,destinationMode,destinationDepth,
                source && source!=Py_None ? &sourceProfile : nullptr,
                destination && destination!=Py_None ? &destinationProfile : nullptr,
                readIntent(field(request,"intent")),boolean(field(request,"black_point_compensation")),
                maxLayers,maxPixels,working,boolean(field(request,"clip_rgb8_preview"))}));
            PyRef output(PyList_New(static_cast<Py_ssize_t>(result.size())));
            if (!output) throw std::runtime_error("Python allocation failed");
            for (std::size_t i=0;i<result.size();++i) {
                const auto& layer=result[i];PyRef item(PyDict_New());
                if (!item) throw std::runtime_error("Python allocation failed");
                set(item.get(),"id",pyString(layer.id));
                set(item.get(),"width",PyLong_FromUnsignedLong(layer.samples.width));
                set(item.get(),"height",PyLong_FromUnsignedLong(layer.samples.height));
                set(item.get(),"mode",PyUnicode_FromString(modeName(layer.samples.mode)));
                set(item.get(),"depth",PyLong_FromUnsignedLong(static_cast<unsigned>(layer.samples.depth)));
                set(item.get(),"alpha",PyBool_FromLong(layer.samples.alpha));
                set(item.get(),"bytes",PyBytes_FromStringAndSize(reinterpret_cast<const char*>(layer.samples.bytes.data()),
                    static_cast<Py_ssize_t>(layer.samples.bytes.size())));
                PyList_SET_ITEM(output.get(),static_cast<Py_ssize_t>(i),item.release());
            }
            return output.release();
        }
        if (op == "color_vision") {
            const auto image=readImage(field(request,"image",true));
            const auto values=readNumbers(field(request,"matrix",true));
            if (values.size()!=9) bad("Color-vision matrix must contain nine numbers");
            std::array<double,9> matrix{};
            std::copy(values.begin(),values.end(),matrix.begin());
            const auto limit=integer(field(request,"maximum_pixels",true),"maximum_pixels");
            return pyImage(checked(ColorVisionTransform{}.execute({image,matrix,limit})));
        }
        if (op == "proof") return pyImage(checked(SoftProofTransform{}.execute(readProof(request))));
        if (op == "gamut") {
            auto mask = checked(GamutWarningMaskGenerator{}.execute(readProof(request)));
            return PyBytes_FromStringAndSize(reinterpret_cast<const char*>(mask.data()), static_cast<Py_ssize_t>(mask.size()));
        }
        bad("Unknown color operation");
    } catch (const std::invalid_argument& e) {
        PyErr_Clear(); PyErr_SetString(PyExc_ValueError, e.what()); return nullptr;
    } catch (const std::exception& e) {
        if (!PyErr_Occurred()) PyErr_SetString(PyExc_RuntimeError, e.what());
        return nullptr;
    }
}
PyMethodDef methods[] = {{"execute", execute, METH_VARARGS, "Execute one color-management operation."}, {nullptr, nullptr, 0, nullptr}};
PyModuleDef module = {PyModuleDef_HEAD_INIT, "_iicolormanager", "Native color-management bridge.", -1, methods, nullptr, nullptr, nullptr, nullptr};
} // namespace
PyMODINIT_FUNC PyInit__iicolormanager() { return PyModule_Create(&module); }
