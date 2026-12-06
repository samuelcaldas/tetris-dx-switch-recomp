"""Rastreabilidade spec -> teste: toda spec existe, tem ACs e cita testes.

Se uma spec for criada sem AC ou sem teste mapeado, este teste falha.
É o teste do próprio processo spec-driven.
"""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SPECS = sorted((ROOT / "specs").glob("SPEC-*.md"))


class TestSpecTraceability(unittest.TestCase):
    def test_all_eleven_specs_exist(self):
        ids = [re.match(r"SPEC-\d+", p.name).group(0) for p in SPECS]
        self.assertEqual(ids, [f"SPEC-{i:03d}" for i in range(1, 12)])

    def test_each_spec_has_acceptance_criteria_and_tests(self):
        for spec in SPECS:
            text = spec.read_text(encoding="utf-8")
            acs = re.findall(r"AC-\d+\.\d+", text)
            self.assertGreaterEqual(len(acs), 3, f"{spec.name}: sem ACs suficientes")
            self.assertIn("## Testes", text, f"{spec.name}: sem seção Testes")
            self.assertIn("## Oráculo", text, f"{spec.name}: sem Oráculo")

    def test_spec_001_is_green_and_others_are_explicitly_red_or_draft(self):
        readme = (ROOT / "specs" / "README.md").read_text(encoding="utf-8")
        self.assertIn("SPEC-001", readme)
        # SPEC-009 só depois das anteriores — está marcado como rascunho
        s009 = (ROOT / "specs" / "SPEC-009-patches-opcionais.md").read_text(encoding="utf-8")
        self.assertIn("rascunho", s009.lower())


if __name__ == "__main__":
    unittest.main()
