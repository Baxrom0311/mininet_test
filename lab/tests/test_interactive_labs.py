"""Unit and Integration Tests for Cisco NetAcad Interactive Guided Lab Runner & Auto-Scorer.

Tests:
- Guided Labs catalog and 3-Tier progressive hints structure.
- Step-by-step scoring engine check_lab_step() across multiple labs.
- Tier 3 Auto-Fix apply_step_autofix() functionality and verification.
- SHA-256 verifiable digital certificate generation and tamper detection.
- FastAPI REST API endpoints:
    GET  /api/education/guided/labs
    POST /api/education/guided/check
    POST /api/education/guided/autofix
    POST /api/education/guided/certificate
"""

import unittest
from fastapi.testclient import TestClient

from lab.education.interactive_runner import (
    apply_step_autofix,
    check_lab_step,
    generate_certificate,
    get_guided_labs_catalog,
    verify_certificate,
)
from lab.server import create_app


class TestInteractiveGuidedLabs(unittest.TestCase):
    def setUp(self):
        self.app = create_app("demo")
        self.client = TestClient(self.app)

    def test_guided_labs_catalog_structure(self):
        catalog = get_guided_labs_catalog()
        self.assertGreaterEqual(len(catalog), 7)

        lab_ids = [l["lab_id"] for l in catalog]
        self.assertIn("lab1", lab_ids)
        self.assertIn("lab2", lab_ids)
        self.assertIn("lab3", lab_ids)
        self.assertIn("lab4", lab_ids)
        self.assertIn("lab5", lab_ids)
        self.assertIn("lab6", lab_ids)
        self.assertIn("lab7", lab_ids)
        self.assertIn("ccna_enterprise_routing", lab_ids)

        for lab in catalog:
            self.assertIn("title", lab)
            self.assertIn("description", lab)
            self.assertGreater(lab["max_score"], 0)
            self.assertGreater(lab["steps_count"], 0)
            self.assertEqual(len(lab["steps"]), lab["steps_count"])

            for step in lab["steps"]:
                self.assertIn("step_id", step)
                self.assertIn("name", step)
                self.assertIn("points", step)
                self.assertIn("hints", step)
                hints = step["hints"]
                self.assertIn("tier1", hints)
                self.assertIn("tier2", hints)
                self.assertTrue(hints.get("tier3_autofix_available"))
                # Tier 1 Nazariya matni bo'lishi kerak
                self.assertTrue(len(hints["tier1"]) > 10)
                # Tier 2 CLI buyruqlari mavjud bo'lishi kerak
                self.assertTrue(len(hints["tier2"]) > 5)

    def test_check_lab_step_failing_and_passing(self):
        # 1. Bo'sh topologiyada host_ip tekshirish (FAIL bo'lishi kerak)
        empty_project = {"version": 1, "name": "empty", "devices": {}}
        res_fail = check_lab_step(empty_project, None, "lab1", "host_ip")
        self.assertTrue(res_fail["ok"])
        self.assertEqual(res_fail["step_id"], "host_ip")
        self.assertFalse(res_fail["passed"])
        self.assertEqual(res_fail["points_awarded"], 0.0)
        self.assertIsNotNone(res_fail["hints"]["tier1"])
        self.assertIsNotNone(res_fail["hints"]["tier2"])

        # 2. Host sozlangan topologiyada tekshirish (PASS bo'lishi kerak)
        configured_project = {
            "version": 1,
            "name": "lab1_configured",
            "devices": {
                "PC1": {
                    "type": "host",
                    "config": {
                        "interfaces": {
                            "PC1-eth1": {"ip": "192.168.1.10/24"}
                        },
                        "gateway": "192.168.1.1",
                    },
                },
                "R1": {
                    "type": "router",
                    "config": {
                        "interfaces": {
                            "R1-eth1": {"ip": "192.168.1.1/24"},
                            "R1-eth2": {"ip": "10.0.0.1/30"},
                        }
                    },
                },
                "R2": {
                    "type": "router",
                    "config": {
                        "interfaces": {
                            "R2-eth2": {"ip": "10.0.0.2/30"}
                        }
                    },
                },
            },
        }

        res_pass = check_lab_step(configured_project, None, "lab1", "host_ip")
        self.assertTrue(res_pass["ok"])
        self.assertTrue(res_pass["passed"])
        self.assertEqual(res_pass["points_awarded"], 20.0)

        # WAN interconnect subnet tekshiruvi
        res_wan = check_lab_step(configured_project, None, "lab1", "wan_subnet")
        self.assertTrue(res_wan["passed"])
        self.assertEqual(res_wan["points_awarded"], 20.0)

    def test_apply_step_autofix_lab1(self):
        project = {"version": 1, "name": "test_autofix", "devices": {}}

        # Dastlab tekshiramiz — o'tmaydi
        check1 = check_lab_step(project, None, "lab1", "host_ip")
        self.assertFalse(check1["passed"])

        # Tier 3: Auto-Fix qo'llash
        fix_res = apply_step_autofix(project, "lab1", "host_ip")
        self.assertTrue(fix_res["ok"])
        self.assertTrue(fix_res["modified"])
        self.assertIn("PC1", project["devices"])

        # Qayta tekshiramiz — endi PASS bo'lishi kerak!
        check2 = check_lab_step(project, None, "lab1", "host_ip")
        self.assertTrue(check2["passed"])
        self.assertEqual(check2["points_awarded"], 20.0)

    def test_apply_step_autofix_ccna_enterprise_routing(self):
        project = {"version": 1, "name": "ccna_test", "devices": {}}

        # R1 OSPF tekshiruvi va avto-tuzatish
        fix_ospf = apply_step_autofix(project, "ccna_enterprise_routing", "r1_ospf")
        self.assertTrue(fix_ospf["ok"])
        self.assertTrue(fix_ospf["modified"])
        self.assertEqual(project["devices"]["R1"]["ospf_area"], "0.0.0.0")

        # R1 FW Default policy tekshiruvi va avto-tuzatish
        fix_fw = apply_step_autofix(project, "ccna_enterprise_routing", "r1_fw")
        self.assertTrue(fix_fw["ok"])
        self.assertEqual(project["devices"]["R1"]["firewall_default_policy"], "drop")

        # SW1 VLAN access tekshiruvi va avto-tuzatish
        fix_vlan = apply_step_autofix(project, "ccna_enterprise_routing", "sw1_vlan")
        self.assertTrue(fix_vlan["ok"])
        self.assertEqual(project["devices"]["SW1"]["vlan_access"], 10)

        # Bosqichma-bosqich tekshiruv
        check_ospf = check_lab_step(project, None, "ccna_enterprise_routing", "r1_ospf")
        self.assertTrue(check_ospf["passed"])

        check_fw = check_lab_step(project, None, "ccna_enterprise_routing", "r1_fw")
        self.assertTrue(check_fw["passed"])

    def test_apply_step_autofix_lab4_firewall(self):
        project = {"version": 1, "name": "fw_lab", "devices": {}}

        # fw_engine avto-tuzatish
        fix_engine = apply_step_autofix(project, "lab4", "fw_engine")
        self.assertTrue(fix_engine["modified"])
        self.assertTrue(project["devices"]["R1"]["config"]["firewall"]["enabled"])

        # block_telnet avto-tuzatish
        fix_telnet = apply_step_autofix(project, "lab4", "block_telnet")
        self.assertTrue(fix_telnet["modified"])

        # permit_ssh avto-tuzatish
        fix_ssh = apply_step_autofix(project, "lab4", "permit_ssh")
        self.assertTrue(fix_ssh["modified"])

        # default_deny avto-tuzatish
        fix_deny = apply_step_autofix(project, "lab4", "default_deny")
        self.assertTrue(fix_deny["modified"])
        self.assertEqual(project["devices"]["R1"]["config"]["firewall"]["default_policy"], "drop")

    def test_certificate_generation_and_tamper_verification(self):
        student = "Bobur Mirzo"
        lab_id = "lab1"
        score = 95.0

        cert = generate_certificate(student_name=student, lab_id=lab_id, score=score)

        # Metadata tekshiruvi
        self.assertTrue(cert["passed"])
        self.assertEqual(cert["student_name"], student)
        self.assertEqual(cert["score"], 95.0)
        self.assertEqual(cert["percentage"], 95.0)
        self.assertEqual(cert["grade_letter"], "A+")
        self.assertEqual(cert["status"], "HONOR_ROLL")
        self.assertIn("NETLAB-LAB1-", cert["certificate_id"])
        self.assertTrue(len(cert["verification_hash"]) == 64)  # 256-bit hex
        self.assertIn("<svg", cert["certificate_svg"])
        self.assertIn("Bobur Mirzo", cert["certificate_svg"])
        self.assertIn("OFFICIAL SEAL", cert["certificate_svg"])

        # Asllikni tekshirish (Signature Verification)
        ver1 = verify_certificate(cert)
        self.assertTrue(ver1["valid"])
        self.assertFalse(ver1["tampered"])

        # Soxtalashtirish (Tampering) sinovi: ballni o'zgartirish
        tampered_cert = dict(cert)
        tampered_cert["score"] = 100.0  # 95 o'rniga 100 qilingan
        ver_tampered = verify_certificate(tampered_cert)
        self.assertFalse(ver_tampered["valid"])
        self.assertTrue(ver_tampered["tampered"])

        # Talaba ismini o'zgartirish
        tampered_name = dict(cert)
        tampered_name["student_name"] = "Boshqa Talaba"
        ver_name = verify_certificate(tampered_name)
        self.assertFalse(ver_name["valid"])
        self.assertTrue(ver_name["tampered"])

        # Yiqilgan talaba uchun sertifikat (Failed)
        fail_cert = generate_certificate(student_name="Sinov", lab_id="lab1", score=50.0)
        self.assertFalse(fail_cert["passed"])
        self.assertEqual(fail_cert["status"], "FAILED")
        self.assertEqual(fail_cert["grade_letter"], "F")

    def test_api_guided_labs_endpoints(self):
        # 1. GET /api/education/guided/labs
        r_labs = self.client.get("/api/education/guided/labs")
        self.assertEqual(r_labs.status_code, 200)
        data = r_labs.json()
        self.assertTrue(data["ok"])
        self.assertGreaterEqual(len(data["labs"]), 7)

        # 2. POST /api/education/guided/check
        r_check = self.client.post(
            "/api/education/guided/check",
            json={"lab_id": "lab1", "step_id": "host_ip", "project": {}},
        )
        self.assertEqual(r_check.status_code, 200)
        chk_data = r_check.json()
        self.assertTrue(chk_data["ok"])
        self.assertEqual(chk_data["step_id"], "host_ip")
        self.assertFalse(chk_data["passed"])
        self.assertIn("tier1", chk_data["hints"])
        self.assertIn("tier2", chk_data["hints"])

        # 3. POST /api/education/guided/autofix
        r_fix = self.client.post(
            "/api/education/guided/autofix",
            json={"lab_id": "lab1", "step_id": "host_ip", "project": {}},
        )
        self.assertEqual(r_fix.status_code, 200)
        fix_data = r_fix.json()
        self.assertTrue(fix_data["ok"])
        self.assertTrue(fix_data["modified"])
        self.assertIn("step_result", fix_data)
        self.assertTrue(fix_data["step_result"]["passed"])

        # 4. POST /api/education/guided/certificate
        r_cert = self.client.post(
            "/api/education/guided/certificate",
            json={
                "student_name": "Farxod Aliyev",
                "lab_id": "lab1",
                "score": 90.0,
                "max_score": 100.0,
            },
        )
        self.assertEqual(r_cert.status_code, 200)
        c_data = r_cert.json()
        self.assertTrue(c_data["ok"])
        c = c_data["certificate"]
        self.assertEqual(c["student_name"], "Farxod Aliyev")
        self.assertEqual(c["score"], 90.0)
        self.assertEqual(c["grade_letter"], "A")
        self.assertTrue(c["passed"])
        self.assertIn("verification_hash", c)
        self.assertIn("<svg", c["certificate_svg"])


if __name__ == "__main__":
    unittest.main()
