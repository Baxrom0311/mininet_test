"""Cisco NetAcad Style Automated Lab Grader & Rubric Scoring Engine."""

from .grader import (
    AutoGraderEngine,
    CheckResult,
    ChecklistItem,
    GradeReport,
    LAB_RUBRICS,
    NetAcadGrader,
    auto_grader,
)
from .lab_templates import (
    LAB_TEMPLATES,
    get_lab_template,
    list_available_labs,
)
from .interactive_runner import (
    apply_step_autofix,
    check_lab_step,
    generate_certificate,
    get_guided_labs_catalog,
    verify_certificate,
)

__all__ = [
    "ChecklistItem",
    "CheckResult",
    "GradeReport",
    "NetAcadGrader",
    "AutoGraderEngine",
    "LAB_RUBRICS",
    "LAB_TEMPLATES",
    "auto_grader",
    "list_available_labs",
    "get_lab_template",
    "check_lab_step",
    "apply_step_autofix",
    "generate_certificate",
    "verify_certificate",
    "get_guided_labs_catalog",
]
