import hashlib
import json
import tempfile
import unittest
from pathlib import Path

from calibration_workflow.camera_export import prepare_install_package


class LiteInstallPackageTests(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix='hscalib-lite-package-'))
        (self.directory / 'camera_config.yaml').write_text('%YAML:1.0\nfixture: 1\n')

    def test_package_binds_model_serial_and_exact_camera_bytes(self):
        prepare_install_package({'sn': 'device-1'}, self.directory)
        packet = json.loads((self.directory / 'camera-install.json').read_text(encoding="utf-8"))
        manifest = packet['manifest']
        canonical = json.dumps(manifest, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode()
        camera = (self.directory / 'camera_config.yaml').read_bytes()
        self.assertEqual(packet['bundle_hash'], hashlib.sha256(canonical).hexdigest())
        self.assertEqual((manifest['device_sn'], manifest['device_model'], manifest['platform'], manifest['package_kind']),
                         ('device-1', 'orbvi-4v-lite', 'x5', 'camera_lite'))
        self.assertEqual(manifest['files'], [{'path': 'camera_config.yaml', 'sha256': hashlib.sha256(camera).hexdigest()}])
        self.assertEqual(packet['files'][0]['content'].encode(), camera)

    def test_rejects_invalid_serial_and_unsafe_camera_content(self):
        for serial in ('', '../other', ' 原文/中文 #设备? ', 'x' * 65, None):
            with self.subTest(serial=serial), self.assertRaises(ValueError):
                prepare_install_package({'sn': serial}, self.directory)
        for content in (b'', b'invalid\0yaml', b'\xff'):
            (self.directory / 'camera_config.yaml').write_bytes(content)
            with self.subTest(content=content), self.assertRaises(ValueError):
                prepare_install_package({'sn': 'device-1'}, self.directory)


if __name__ == '__main__':
    unittest.main()
