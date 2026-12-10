"""Exercise the public Python API against an in-memory ICC fixture."""
import os
import subprocess
import unittest

import iiColorManager as cm


def srgb_profile():
    result = subprocess.run([os.environ["IICOLORMANAGER_TEST_PROFILE_GENERATOR"]],
                            check=True, stdout=subprocess.PIPE)
    return {"id": "srgb", "bytes": result.stdout}


class ColorManagementTests(unittest.TestCase):
    def test_direct_spot_separation(self):
        image = {"width": 1, "height": 1, "mode": "rgb", "channels": 3,
                 "samples": [1.0, 0.5, 0.0], "alpha": [0.25]}
        inks = [{"name": name, "lab": lab, "curve": [[0, 0], [1, 1]]}
                for name, lab in (("Cyan", [55, -30, -40]),
                                  ("Magenta", [60, 50, -10]), ("Yellow", [90, -5, 80]))]
        result = cm.ProcessToSpotChannels().execute({"image": image, "inks": inks,
                                                       "maximum_pixels": 1, "maximum_bytes": 4096})
        self.assertEqual(result["samples"], [0.0, 0.5, 1.0])
        self.assertEqual(result["alpha"], [0.25])
        with self.assertRaises(ValueError):
            cm.ProcessToSpotChannels().execute({"image": image, "inks": inks,
                                                "maximum_pixels": 1, "maximum_bytes": 8})

    def test_native_roundtrip_catalog_assignment_and_proof(self):
        profile = srgb_profile()
        parsed = cm.IccProfileParser().execute(profile)
        self.assertEqual((parsed.id, parsed.color_space, parsed.channels), ("srgb", "RGB ", 3))
        self.assertEqual(parsed.description, "\uc0c9\uc0c1 \ud504\ub85c\ud30c\uc77c")
        with self.assertRaises(ValueError):
            cm.IccProfileParser().execute({"id": "bad", "bytes": b"bad"})
        catalog = cm.ColorProfileCatalog().execute({"action": "upsert", "profile": profile})
        self.assertEqual(catalog[0]["descriptor"]["id"], "srgb")
        found = cm.ColorProfileCatalog().execute({"action": "find", "id": "srgb", "entries": catalog})
        self.assertEqual(found[0]["profile"], profile)
        image = {"width": 1, "height": 1, "mode": "rgb", "channels": 3,
                 "samples": [0.2, 0.4, 0.6], "alpha": [0.5]}
        document = {"image": image, "policy": {"profile_id": "srgb"}}
        assigned = cm.ProfileAssignment().execute({"document": document, "profile": profile})
        self.assertEqual(assigned["image"]["samples"], image["samples"])
        transformed = cm.IccColorTransform().execute({"image": image, "source_profile": profile,
                    "destination_profile": profile, "destination_mode": "rgb"})
        self.assertAlmostEqual(transformed["samples"][1], 0.4, places=3)
        self.assertEqual(transformed["alpha"], [0.5])
        proof = {"image": image, "source_profile": profile, "display_profile": profile, "proof_profile": profile}
        self.assertEqual(len(cm.SoftProofTransform().execute(proof)["samples"]), 3)
        self.assertEqual(len(cm.GamutWarningMaskGenerator().execute(proof)), 1)
        converted = cm.DocumentColorModeConverter().execute({"document": document, "source_profile": profile,
                    "destination_profile": profile, "destination_mode": "indexed", "palette": [[0, 0, 0], [1, 1, 1]]})
        self.assertEqual(converted["image"]["mode"], "indexed")
        ink = {"name": "Black", "lab": [0, 0, 0], "curve": [[0, 0], [1, 1]]}
        for mode in ("duotone", "multichannel"):
            spot = cm.DocumentColorModeConverter().execute({"document": document, "source_profile": profile,
                        "destination_mode": mode, "inks": [ink]})
            preview = cm.DocumentColorModeConverter().execute({"document": spot, "destination_profile": profile,
                        "destination_mode": "rgb"})
            self.assertEqual((spot["image"]["mode"], len(preview["image"]["samples"])), (mode, 3))


if __name__ == "__main__":
    unittest.main()
