"""Python access to the native, in-memory iiColorManager operations.

Requests and results are dictionaries whose fields are documented in
``docs/ColorManagement.md``. ICC profiles are supplied as bytes; no system
profile discovery or file access is performed by these objects.
"""
from dataclasses import asdict, dataclass

import _iicolormanager as _native


@dataclass(frozen=True)
class ColorProfileDescriptor:
    """Metadata parsed from one caller-supplied ICC profile."""

    id: str
    description: str
    color_space: str
    connection_space: str
    device_class: str
    version: float
    channels: int


@dataclass(frozen=True)
class DocumentColorPolicy:
    """Document profile identity and ICC rendering options."""

    profile_id: str = ""
    intent: str = "relative"
    black_point_compensation: bool = False

    def as_dict(self):
        """Return a policy dictionary suitable for a document request."""
        return asdict(self)


class IccProfileParser:
    """Parse caller-owned ICC bytes without inspecting system profiles."""

    def execute(self, profile):
        """Validate profile bytes and return their descriptor."""
        return ColorProfileDescriptor(**_native.execute("parse", profile))


class BuiltinColorProfileFactory:
    """Construct an explicit sRGB, linear sRGB, D50 Lab or gamma-gray ICC profile."""

    def execute(self, request):
        """Return owned ICC bytes under the caller's identity and byte limit."""
        return _native.execute("builtin_profile", request)


class ColorProfileCatalog:
    """Transform a caller-owned catalog value; the caller persists the result."""

    def execute(self, request):
        """List, find, upsert or remove entries in the supplied catalog."""
        return _native.execute("catalog", request)


class ProfileAssignment:
    """Change document profile metadata while preserving the pixel buffers."""

    def execute(self, request):
        """Assign a compatible profile without changing pixel values."""
        return _native.execute("assign", request)


class IccColorTransform:
    """Use explicit source and destination ICC profiles for native samples."""

    def execute(self, request):
        """Transform native-channel pixels between explicit ICC profiles."""
        return _native.execute("transform", request)


class DocumentColorModeConverter:
    """Convert an independent flattened document using the supplied color data."""

    def execute(self, request):
        """Convert a document's samples and return a new document."""
        return _native.execute("convert", request)


class ProcessToSpotChannels:
    """Convert explicit Gray, RGB or CMYK process samples to named spot inks."""

    def execute(self, request):
        """Return independent samples and preserve the input alpha and precision."""
        return _native.execute("process_to_spot", request)


class IccExtendedColorTransform:
    """Transform finite HDR Gray/RGB through explicit non-LUT profiles."""

    def execute(self, request):
        """Return extended samples without implicit display clipping."""
        options=dict(request)
        options["extended_range"]=True
        return _native.execute("transform", options)


class NativeColorSampleCodec:
    """Encode or decode bounded 8/16-bit or floating-point native channels."""

    def execute(self, request):
        """Transform caller-owned sample data without implicit profile access."""
        return _native.execute("native_samples", request)


def convert_native_layers(request):
    """Convert independent native raster assets with explicit ICC profiles.

    All assets are returned together; a failure leaves the caller's data
    untouched. Layer identifiers and alpha presence survive the conversion.
    """
    return _native.execute("convert_native_layers", request)


class ColorVisionTransform:
    """Apply a caller-supplied linear-light sRGB color-vision matrix."""

    def execute(self, request):
        """Return an independent RGB image and preserve its alpha channel."""
        return _native.execute("color_vision", request)


class SoftProofTransform:
    """Simulate the requested proofing device using a separate display profile."""

    def execute(self, request):
        """Return a display RGB simulation of the supplied proof profile."""
        return _native.execute("proof", request)


class GamutWarningMaskGenerator:
    """Identify proof-gamut warnings without modifying global CMS alarm colors."""

    def execute(self, request):
        """Return one byte per pixel: 1 marks a proof-gamut warning."""
        return _native.execute("gamut", request)
