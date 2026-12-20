"""Generate the standalone Nemesis/Pandora behavior patch for GripSwitch.

Reads clean vanilla Skyrim SE behavior XMLs (decompiled from Nemesis's
cached_behaviors via hkxcmd) and emits Nemesis_Engine/mod/gripswitch/.

Each patched graph declares:
  - INT32 variable `iGripSwitchMode` (0 = 2H vanilla, 1 = 2H held in 1H right hand)
  - Event `GripSwitchEvent` (smoothly transitions active idle/locomotion state machines)

Every 2H-specific ManualSelectorGenerator slot (indices 5=2HM, 6=2HW) and
2H-specific StateMachineStateInfo is wrapped in a 2-state hkbStateMachine
whose startStateId is bound to `iGripSwitchMode` (state 0 = 2H, state 1 = 1H)
with a 0.15s smooth blend transition on `GripSwitchEvent`.
"""

from __future__ import annotations

import re
import shutil
import sys
from pathlib import Path

MOD_CODE = "gripswitch"
VAR_NAME = "iGripSwitchMode"
EVENT_TO_1H = "GripSwitchTo1H"
EVENT_TO_2H = "GripSwitchTo2H"

STATE_PAIRS: dict[str, list[tuple[str, str]]] = {
    "0_master": [
        ("2HW_Idle", "1HM_Idle"),
        ("2HC_Idle", "1HM_Idle"),
        ("2HW_UnequipState", "1HM_UnequipState"),
        ("2HM_UnequipState", "1HM_UnequipState"),
    ],
    "1hm_behavior": [
        ("AttackLeft_2HW", "AttackLeft_1HMSword"),
        ("AttackLeft_2HM_Sword", "AttackLeft_1HMSword"),
        ("AttackRight_2HW", "AttackRight_1HMSword"),
        ("AttackRight_2HM_Sword", "AttackRight_1HMSword"),
        ("2HW_Idle", "1HM_Idle"),
        ("2HM_Idle", "1HM_Idle"),
        ("2HW_TurnLeft", "1HM_TurnLeft"),
        ("2HM_TurnLeft", "1HM_TurnLeft"),
        ("2HW_TurnRight", "1HM_TurnRight"),
        ("2HM_TurnRight", "1HM_TurnRight"),
    ],
    "1hm_locomotion": [
        ("State05", "State01"),
        ("State06", "State01"),
    ],
    "blockbehavior": [
        ("2HM_BlockIdle", "1HM_BlockIdle"),
        ("2H_Axe_BlockIdle", "1HM_BlockIdle"),
        ("2HM_BlockAnticipate", "1HM_BlockAnticipate"),
        ("2H_Axe_BlockAnticipate", "1HM_BlockAnticipate"),
        ("2HW_BlockHit", "1HM_BlockHit"),
        ("2HW_BlockHitA", "1HM_BlockHitA"),
        ("2HW_BlockHitB", "1HM_BlockHitB"),
        ("2HM_BlockHit", "1HM_BlockHit"),
        ("2HM_BlockHitA", "1HM_BlockHitA"),
        ("2HM_BlockHitB", "1HM_BlockHitB"),
    ],
    "_1stPerson/0_master": [
        ("2HW_Idle", "1HM_Idle"),
        ("2HC_Idle", "1HM_Idle"),
        ("2HW_UnequipState", "1HM_UnequipState"),
        ("2HM_UnequipState", "1HM_UnequipState"),
    ],
    "_1stPerson/1hm_behavior": [
        ("AttackLeft_2HW", "AttackLeft_1HMSword"),
        ("AttackLeft_2HM_Sword", "AttackLeft_1HMSword"),
        ("AttackRight_2HW", "AttackRight_1HMSword"),
        ("AttackRight_2HM_Sword", "AttackRight_1HMSword"),
        ("2HW_Idle", "1HM_Idle"),
        ("2HM_Idle", "1HM_Idle"),
    ],
    "_1stPerson/blockbehavior": [
        ("2HM_BlockIdle", "1HM_BlockIdle"),
        ("2H_Axe_BlockIdle", "1HM_BlockIdle"),
        ("2HM_BlockAnticipate", "1HM_BlockAnticipate"),
        ("2H_Axe_BlockAnticipate", "1HM_BlockAnticipate"),
        ("2HW_BlockHit", "1HM_BlockHit"),
        ("2HW_BlockHitA", "1HM_BlockHitA"),
        ("2HW_BlockHitB", "1HM_BlockHitB"),
        ("2HM_BlockHit", "1HM_BlockHit"),
        ("2HM_BlockHitA", "1HM_BlockHitA"),
        ("2HM_BlockHitB", "1HM_BlockHitB"),
    ],
}

GRAPHS = [
    "0_master",
    "1hm_behavior",
    "1hm_locomotion",
    "weapequip",
    "sprintbehavior",
    "blockbehavior",
    "_1stPerson/0_master",
    "_1stPerson/1hm_behavior",
    "_1stPerson/blockbehavior",
    "_1stPerson/weapequip",
]

SKIP_MSGS = {"DualWield_PowerAttackForwardMSG"}


def write_lf(path: Path, text: str) -> None:
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def parse_objects(xml_text: str) -> dict[str, tuple[str, str]]:
    objs: dict[str, tuple[str, str]] = {}
    for m in re.finditer(
        r'(\t\t<hkobject name="(#\d+)" class="([^"]+)"[^>]*>.*?\n\t\t</hkobject>)',
        xml_text,
        re.S,
    ):
        objs[m.group(2)] = (m.group(3), m.group(1))
    return objs


def make_start_state_binding(obj_id: str) -> str:
    return (
        f'\t\t<hkobject name="{obj_id}" class="hkbVariableBindingSet" signature="0x338ad4ff">\n'
        f'\t\t\t<hkparam name="bindings" numelements="1">\n'
        f'\t\t\t\t<hkobject>\n'
        f'\t\t\t\t\t<hkparam name="memberPath">startStateId</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="variableIndex">$variableID[{VAR_NAME}]$</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="bitIndex">-1</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="bindingType">BINDING_TYPE_VARIABLE</hkparam>\n'
        f'\t\t\t\t</hkobject>\n'
        f'\t\t\t</hkparam>\n'
        f'\t\t\t<hkparam name="indexOfBindingToEnable">-1</hkparam>\n'
        f'\t\t</hkobject>\n'
    )


def make_blend_effect(obj_id: str) -> str:
    return (
        f'\t\t<hkobject name="{obj_id}" class="hkbBlendingTransitionEffect" signature="0xfd8584fe">\n'
        f'\t\t\t<hkparam name="variableBindingSet">null</hkparam>\n'
        f'\t\t\t<hkparam name="userData">0</hkparam>\n'
        f'\t\t\t<hkparam name="name">GS_BlendTransition</hkparam>\n'
        f'\t\t\t<hkparam name="selfTransitionMode">SELF_TRANSITION_MODE_CONTINUE_IF_CYCLIC_BLEND_IF_ACYCLIC</hkparam>\n'
        f'\t\t\t<hkparam name="eventMode">EVENT_MODE_DEFAULT</hkparam>\n'
        f'\t\t\t<hkparam name="duration">0.150000</hkparam>\n'
        f'\t\t\t<hkparam name="toGeneratorStartTimeFraction">0.000000</hkparam>\n'
        f'\t\t\t<hkparam name="flags">0</hkparam>\n'
        f'\t\t\t<hkparam name="endMode">END_MODE_NONE</hkparam>\n'
        f'\t\t\t<hkparam name="blendCurve">BLEND_CURVE_SMOOTH</hkparam>\n'
        f'\t\t</hkobject>\n'
    )


def make_transition_array(obj_id: str, blend_id: str, event_name: str, to_state_id: int) -> str:
    return (
        f'\t\t<hkobject name="{obj_id}" class="hkbStateMachineTransitionInfoArray" signature="0xe397b11e">\n'
        f'\t\t\t<hkparam name="transitions" numelements="1">\n'
        f'\t\t\t\t<hkobject>\n'
        f'\t\t\t\t\t<hkparam name="triggerInterval">\n'
        f'\t\t\t\t\t\t<hkobject>\n'
        f'\t\t\t\t\t\t\t<hkparam name="enterEventId">-1</hkparam>\n'
        f'\t\t\t\t\t\t\t<hkparam name="exitEventId">-1</hkparam>\n'
        f'\t\t\t\t\t\t\t<hkparam name="enterTime">0.000000</hkparam>\n'
        f'\t\t\t\t\t\t\t<hkparam name="exitTime">0.000000</hkparam>\n'
        f'\t\t\t\t\t\t</hkobject>\n'
        f'\t\t\t\t\t</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="initiateInterval">\n'
        f'\t\t\t\t\t\t<hkobject>\n'
        f'\t\t\t\t\t\t\t<hkparam name="enterEventId">-1</hkparam>\n'
        f'\t\t\t\t\t\t\t<hkparam name="exitEventId">-1</hkparam>\n'
        f'\t\t\t\t\t\t\t<hkparam name="enterTime">0.000000</hkparam>\n'
        f'\t\t\t\t\t\t\t<hkparam name="exitTime">0.000000</hkparam>\n'
        f'\t\t\t\t\t\t</hkobject>\n'
        f'\t\t\t\t\t</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="transition">{blend_id}</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="condition">null</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="eventId">$eventID[{event_name}]$</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="toStateId">{to_state_id}</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="fromNestedStateId">0</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="toNestedStateId">0</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="priority">0</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="flags">0</hkparam>\n'
        f'\t\t\t\t</hkobject>\n'
        f'\t\t\t</hkparam>\n'
        f'\t\t</hkobject>\n'
    )


def make_state_info(obj_id: str, name: str, state_id: int, generator: str, transitions: str) -> str:
    return (
        f'\t\t<hkobject name="{obj_id}" class="hkbStateMachineStateInfo" signature="0xed7f9d0">\n'
        f'\t\t\t<hkparam name="variableBindingSet">null</hkparam>\n'
        f'\t\t\t<hkparam name="listeners" numelements="0"></hkparam>\n'
        f'\t\t\t<hkparam name="enterNotifyEvents">null</hkparam>\n'
        f'\t\t\t<hkparam name="exitNotifyEvents">null</hkparam>\n'
        f'\t\t\t<hkparam name="transitions">{transitions}</hkparam>\n'
        f'\t\t\t<hkparam name="generator">{generator}</hkparam>\n'
        f'\t\t\t<hkparam name="name">{name}</hkparam>\n'
        f'\t\t\t<hkparam name="stateId">{state_id}</hkparam>\n'
        f'\t\t\t<hkparam name="probability">1.000000</hkparam>\n'
        f'\t\t\t<hkparam name="enable">true</hkparam>\n'
        f'\t\t</hkobject>\n'
    )


def make_state_machine(obj_id: str, binding_id: str, name: str, s0_id: str, s1_id: str) -> str:
    return (
        f'\t\t<hkobject name="{obj_id}" class="hkbStateMachine" signature="0x816c1dcb">\n'
        f'\t\t\t<hkparam name="variableBindingSet">{binding_id}</hkparam>\n'
        f'\t\t\t<hkparam name="userData">0</hkparam>\n'
        f'\t\t\t<hkparam name="name">{name}</hkparam>\n'
        f'\t\t\t<hkparam name="eventToSendWhenStateOrTransitionChanges">\n'
        f'\t\t\t\t<hkobject>\n'
        f'\t\t\t\t\t<hkparam name="id">-1</hkparam>\n'
        f'\t\t\t\t\t<hkparam name="payload">null</hkparam>\n'
        f'\t\t\t\t</hkobject>\n'
        f'\t\t\t</hkparam>\n'
        f'\t\t\t<hkparam name="startStateChooser">null</hkparam>\n'
        f'\t\t\t<hkparam name="startStateId">0</hkparam>\n'
        f'\t\t\t<hkparam name="returnToPreviousStateEventId">-1</hkparam>\n'
        f'\t\t\t<hkparam name="randomTransitionEventId">-1</hkparam>\n'
        f'\t\t\t<hkparam name="transitionToNextHigherStateEventId">-1</hkparam>\n'
        f'\t\t\t<hkparam name="transitionToNextLowerStateEventId">-1</hkparam>\n'
        f'\t\t\t<hkparam name="syncVariableIndex">-1</hkparam>\n'
        f'\t\t\t<hkparam name="wrapAroundStateId">false</hkparam>\n'
        f'\t\t\t<hkparam name="maxSimultaneousTransitions">32</hkparam>\n'
        f'\t\t\t<hkparam name="startStateMode">START_STATE_MODE_DEFAULT</hkparam>\n'
        f'\t\t\t<hkparam name="selfTransitionMode">SELF_TRANSITION_MODE_NO_TRANSITION</hkparam>\n'
        f'\t\t\t<hkparam name="states" numelements="2">\n'
        f'\t\t\t\t{s0_id} {s1_id}\n'
        f'\t\t\t</hkparam>\n'
        f'\t\t\t<hkparam name="wildcardTransitions">null</hkparam>\n'
        f'\t\t</hkobject>\n'
    )


def insert_before_param_close(body: str, param_name: str, snippet: str) -> str:
    pat = re.compile(
        rf'(<hkparam name="{re.escape(param_name)}"[^>]*>.*?)(\n\t\t\t</hkparam>)',
        re.S,
    )
    m = pat.search(body)
    if not m:
        raise RuntimeError(f"param {param_name!r} not found")
    mod_block = (
        f"\n<!-- MOD_CODE ~{MOD_CODE}~ OPEN -->\n"
        f"{snippet}\n"
        f"<!-- CLOSE -->"
    )
    return body[: m.start(2)] + mod_block + body[m.start(2) :]


def patch_graph(vanilla_xml: Path, out_dir: Path, graph_key: str) -> tuple[int, int]:
    out_dir.mkdir(parents=True, exist_ok=True)
    xml_text = vanilla_xml.read_text(encoding="utf-8", errors="ignore")
    xml_text = re.sub(r"^[ \t]*<!--[^\n]*SERIALIZE_IGNORED[^\n]*-->\r?\n", "", xml_text, flags=re.M)
    objs = parse_objects(xml_text)

    meta: dict[str, str] = {}
    vnames: list[str] = []
    for oid, (cls, body) in objs.items():
        if cls in ("hkbBehaviorGraphStringData", "hkbVariableValueSet", "hkbBehaviorGraphData"):
            meta[cls] = oid
            if cls == "hkbBehaviorGraphStringData":
                m = re.search(r'<hkparam name="variableNames"[^>]*>(.*?)</hkparam>', body, re.S)
                if m:
                    vnames = re.findall(r"<hkcstring>([^<]+)</hkcstring>", m.group(1))

    str_oid = meta["hkbBehaviorGraphStringData"]
    val_oid = meta["hkbVariableValueSet"]
    dat_oid = meta["hkbBehaviorGraphData"]

    # Declare GripSwitchTo1H, GripSwitchTo2H, and iGripSwitchMode in graph metadata
    str_body = insert_before_param_close(
        objs[str_oid][1],
        "eventNames",
        f"\t\t\t\t<hkcstring>{EVENT_TO_1H}</hkcstring>\n"
        f"\t\t\t\t<hkcstring>{EVENT_TO_2H}</hkcstring>",
    )
    str_body = insert_before_param_close(
        str_body,
        "variableNames",
        f"\t\t\t\t<hkcstring>{VAR_NAME}</hkcstring>",
    )
    val_body = insert_before_param_close(
        objs[val_oid][1],
        "wordVariableValues",
        "\t\t\t\t<hkobject>\n\t\t\t\t\t<hkparam name=\"value\">0</hkparam>\n\t\t\t\t</hkobject>",
    )
    dat_body = insert_before_param_close(
        objs[dat_oid][1],
        "variableInfos",
        "\t\t\t\t<hkobject>\n"
        "\t\t\t\t\t<hkparam name=\"role\">\n"
        "\t\t\t\t\t\t<hkobject>\n"
        "\t\t\t\t\t\t\t<hkparam name=\"role\">ROLE_DEFAULT</hkparam>\n"
        "\t\t\t\t\t\t\t<hkparam name=\"flags\">0</hkparam>\n"
        "\t\t\t\t\t\t</hkobject>\n"
        "\t\t\t\t\t</hkparam>\n"
        "\t\t\t\t\t<hkparam name=\"type\">VARIABLE_TYPE_INT32</hkparam>\n"
        "\t\t\t\t</hkobject>",
    )
    dat_body = insert_before_param_close(
        dat_body,
        "eventInfos",
        "\t\t\t\t<hkobject>\n\t\t\t\t\t<hkparam name=\"flags\">0</hkparam>\n\t\t\t\t</hkobject>\n"
        "\t\t\t\t<hkobject>\n\t\t\t\t\t<hkparam name=\"flags\">0</hkparam>\n\t\t\t\t</hkobject>",
    )

    vanilla_written = 0
    added_written = 0

    def write_vanilla(oid: str, content: str) -> None:
        nonlocal vanilla_written
        write_lf(out_dir / f"{oid}.txt", content + "\n")
        vanilla_written += 1

    write_vanilla(str_oid, str_body)
    write_vanilla(val_oid, val_body)
    write_vanilla(dat_oid, dat_body)

    # Shared nodes per graph:
    #   #gripswitch$0 = startStateId binding -> iGripSwitchMode
    #   #gripswitch$1 = 0.15s smooth blend transition effect
    #   #gripswitch$2 = transition array (GripSwitchEvent -> state 1)
    #   #gripswitch$3 = transition array (GripSwitchEvent -> state 0)
    binding_id = f"#{MOD_CODE}$0"
    blend_id = f"#{MOD_CODE}$1"
    trans_to_1 = f"#{MOD_CODE}$2"
    trans_to_0 = f"#{MOD_CODE}$3"
    write_lf(out_dir / f"{binding_id}.txt", make_start_state_binding(binding_id))
    write_lf(out_dir / f"{blend_id}.txt", make_blend_effect(blend_id))
    write_lf(out_dir / f"{trans_to_1}.txt", make_transition_array(trans_to_1, blend_id, EVENT_TO_1H, 1))
    write_lf(out_dir / f"{trans_to_0}.txt", make_transition_array(trans_to_0, blend_id, EVENT_TO_2H, 0))
    added_written += 4
    next_id = 4

    sm_cache: dict[tuple[str, str, bool], str] = {}

    def get_wrapper_sm(gen_2h: str, gen_1h: str, label: str, with_transitions: bool = True) -> str:
        nonlocal next_id, added_written
        key = (gen_2h, gen_1h, with_transitions)
        if key in sm_cache:
            return sm_cache[key]
        sm_id = f"#{MOD_CODE}${next_id}"
        s0_id = f"#{MOD_CODE}${next_id + 1}"
        s1_id = f"#{MOD_CODE}${next_id + 2}"
        next_id += 3
        t0 = trans_to_1 if with_transitions else "null"
        t1 = trans_to_0 if with_transitions else "null"
        write_lf(out_dir / f"{s0_id}.txt", make_state_info(s0_id, f"GS_{label}_2H", 0, gen_2h, t0))
        write_lf(out_dir / f"{s1_id}.txt", make_state_info(s1_id, f"GS_{label}_1H", 1, gen_1h, t1))
        write_lf(out_dir / f"{sm_id}.txt", make_state_machine(sm_id, binding_id, f"GS_{label}", s0_id, s1_id))
        added_written += 3
        sm_cache[key] = sm_id
        return sm_id
    # Patch right-hand weapon-type ManualSelectorGenerators (slots 5 & 6 -> 1H slot 1)
    rh_bindings: set[str] = set()
    for oid, (cls, body) in objs.items():
        if cls == "hkbVariableBindingSet":
            for bm in re.finditer(
                r'<hkparam name="memberPath">([^<]+)</hkparam>.*?<hkparam name="variableIndex">(\d+)</hkparam>',
                body,
                re.S,
            ):
                vidx = int(bm.group(2))
                vname = vnames[vidx] if vidx < len(vnames) else ""
                if bm.group(1) == "selectedGeneratorIndex" and vname in ("iRightHandEquipped", "iRightHandType"):
                    rh_bindings.add(oid)

    for oid, (cls, body) in objs.items():
        if cls != "hkbManualSelectorGenerator":
            continue
        vb = re.search(r'<hkparam name="variableBindingSet">([^<]+)</hkparam>', body)
        nm = re.search(r'<hkparam name="name">([^<]+)</hkparam>', body)
        gm = re.search(r'(<hkparam name="generators" numelements="(\d+)">)(.*?)(</hkparam>)', body, re.S)
        if not (vb and vb.group(1) in rh_bindings and gm and int(gm.group(2)) >= 7):
            continue
        msg_name = nm.group(1) if nm else oid
        if msg_name in SKIP_MSGS:
            continue

        gens = gm.group(3).split()
        if gens[5] == gens[1] and gens[6] == gens[1]:
            continue

        use_trans = not graph_key.endswith("weapequip")
        sel5 = get_wrapper_sm(gens[5], gens[1], f"{msg_name}_2HM", use_trans) if gens[5] != gens[1] else gens[5]
        sel6 = get_wrapper_sm(gens[6], gens[1], f"{msg_name}_2HW", use_trans) if gens[6] != gens[1] else gens[6]

        lines = []
        for idx, g in enumerate(gens):
            if idx == 5:
                lines.append(f"<!-- MOD_CODE ~{MOD_CODE}~ OPEN -->")
                lines.append(f"\t\t\t\t{sel5}")
                lines.append(f"\t\t\t\t{sel6}")
                lines.append("<!-- ORIGINAL -->")
                lines.append(f"\t\t\t\t{gens[5]}")
                lines.append(f"\t\t\t\t{gens[6]}")
                lines.append("<!-- CLOSE -->")
            elif idx == 6:
                continue
            else:
                lines.append(f"\t\t\t\t{g}")

        new_param = f"{gm.group(1)}\n" + "\n".join(lines) + f"\n\t\t\t{gm.group(4)}"
        patched = body[: gm.start()] + new_param + body[gm.end() :]
        write_vanilla(oid, patched)

    # Patch 2H StateMachineStateInfo nodes to route to their 1H counterparts
    pairs = STATE_PAIRS.get(graph_key, [])
    if pairs:
        by_name: dict[str, tuple[str, str, str]] = {}
        for oid, (cls, body) in objs.items():
            if cls != "hkbStateMachineStateInfo":
                continue
            nm = re.search(r'<hkparam name="name">([^<]+)</hkparam>', body)
            gn = re.search(r'<hkparam name="generator">([^<]+)</hkparam>', body)
            if nm and gn:
                by_name[nm.group(1)] = (oid, gn.group(1), body)

        for name_2h, name_1h in pairs:
            if name_2h not in by_name or name_1h not in by_name:
                raise RuntimeError(f"{graph_key}: missing state pair {name_2h} -> {name_1h}")
            oid_2h, gen_2h, body_2h = by_name[name_2h]
            _, gen_1h, _ = by_name[name_1h]
            use_trans = not graph_key.endswith("weapequip")
            sm = get_wrapper_sm(gen_2h, gen_1h, name_2h, use_trans)
            patched = re.sub(
                r'(\t\t\t<hkparam name="generator">)(#\d+)(</hkparam>)',
                lambda m: (
                    f"<!-- MOD_CODE ~{MOD_CODE}~ OPEN -->\n"
                    f"{m.group(1)}{sm}{m.group(3)}\n"
                    f"<!-- ORIGINAL -->\n"
                    f"{m.group(1)}{m.group(2)}{m.group(3)}\n"
                    f"<!-- CLOSE -->"
                ),
                body_2h,
                count=1,
            )
            write_vanilla(oid_2h, patched)

    # Add missing stateId 5 (2HM) & 6 (2HW) entries to 1HM_H2H_Readied_Default_Behavior
    # and H2H_RightBodyHook_Behavior so reverting to 2H never falls back to state 0 (H2H)
    if graph_key in ("1hm_behavior", "_1stPerson/1hm_behavior"):
        for sm_name in ("1HM_H2H_Readied_Default_Behavior", "H2H_RightBodyHook_Behavior"):
            for oid, (cls, body) in objs.items():
                if cls != "hkbStateMachine":
                    continue
                nm = re.search(r'<hkparam name="name">([^<]+)</hkparam>', body)
                if not (nm and nm.group(1) == sm_name):
                    continue
                st_m = re.search(r'(<hkparam name="states" numelements="(\d+)">)(.*?)(</hkparam>)', body, re.S)
                if not st_m:
                    continue
                existing = st_m.group(3).split()
                gen_1h = None
                for sid in existing:
                    sbody = objs.get(sid, ("", ""))[1]
                    if '<hkparam name="stateId">1</hkparam>' in sbody:
                        gm = re.search(r'<hkparam name="generator">([^<]+)</hkparam>', sbody)
                        if gm:
                            gen_1h = gm.group(1)
                            break
                if not gen_1h:
                    continue
                s5_id = f"#{MOD_CODE}${next_id}"
                s6_id = f"#{MOD_CODE}${next_id + 1}"
                next_id += 2
                write_lf(out_dir / f"{s5_id}.txt", make_state_info(s5_id, f"GS_{sm_name}_2HM", 5, gen_1h, "null"))
                write_lf(out_dir / f"{s6_id}.txt", make_state_info(s6_id, f"GS_{sm_name}_2HW", 6, gen_1h, "null"))
                added_written += 2
                lines = [f"\t\t\t\t{s}" for s in existing]
                lines.append(f"<!-- MOD_CODE ~{MOD_CODE}~ OPEN -->")
                lines.append(f"\t\t\t\t{s5_id} {s6_id}")
                lines.append("<!-- CLOSE -->")
                new_param = f"{st_m.group(1)}\n" + "\n".join(lines) + f"\n\t\t\t{st_m.group(4)}"
                write_vanilla(oid, body[: st_m.start()] + new_param + body[st_m.end() :])
                break

        # Add GripSwitchEvent self-transition on Weap_IdleState so Weap_IdleType_Behavior
        # (SELF_TRANSITION_MODE_TRANSITION_TO_START_STATE) re-enters Weap_Idle_Behavior
        # and re-evaluates startStateId = iRightHandType on every 2H <-> 1H toggle
        for oid, (cls, body) in objs.items():
            if cls == "hkbStateMachineStateInfo" and '<hkparam name="name">Weap_IdleState</hkparam>' in body:
                tm = re.search(r'<hkparam name="transitions">(#\d+)</hkparam>', body)
                if tm and tm.group(1) in objs:
                    tr_oid = tm.group(1)
                    tr_body = objs[tr_oid][1]
                    def make_idle_reenter(evt_name: str) -> str:
                        return (
                            "\t\t\t\t<hkobject>\n"
                            "\t\t\t\t\t<hkparam name=\"triggerInterval\">\n"
                            "\t\t\t\t\t\t<hkobject>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t</hkobject>\n"
                            "\t\t\t\t\t</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"initiateInterval\">\n"
                            "\t\t\t\t\t\t<hkobject>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t</hkobject>\n"
                            "\t\t\t\t\t</hkparam>\n"
                            f"\t\t\t\t\t<hkparam name=\"transition\">{blend_id}</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"condition\">null</hkparam>\n"
                            f"\t\t\t\t\t<hkparam name=\"eventId\">$eventID[{evt_name}]$</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"toStateId\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"fromNestedStateId\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"toNestedStateId\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"priority\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"flags\">0</hkparam>\n"
                            "\t\t\t\t</hkobject>"
                        )
                    snippet = make_idle_reenter(EVENT_TO_1H) + "\n" + make_idle_reenter(EVENT_TO_2H)
                    write_vanilla(tr_oid, insert_before_param_close(tr_body, "transitions", snippet))
                break
        # Add GripSwitchTo2H wildcard transitions on 1HM_Readied_BehaviorGraph so reverting
        # from any 1H readied state (e.g. 1HM_H2H_Readied after spell/offhand unequip) exits
        # 1HM_H2H_Readied_Default_Behavior and cleanly re-enters 2GS_Readied (5) or 2HM_Readied (6).
        for oid, (cls, body) in objs.items():
            if cls == "hkbStateMachine" and '<hkparam name="name">1HM_Readied_BehaviorGraph</hkparam>' in body:
                wt = re.search(r'<hkparam name="wildcardTransitions">(#\d+)</hkparam>', body)
                if wt and wt.group(1) in objs:
                    wt_oid = wt.group(1)
                    wt_body = objs[wt_oid][1]
                    cond5_id = f"#{MOD_CODE}${next_id}"
                    cond6_id = f"#{MOD_CODE}${next_id + 1}"
                    next_id += 2
                    for cid, lh_val in ((cond5_id, 5), (cond6_id, 6)):
                        write_lf(
                            out_dir / f"{cid}.txt",
                            f'\t\t<hkobject name="{cid}" class="hkbExpressionCondition" signature="0x1c3c1045">\n'
                            f'\t\t\t<hkparam name="expression">iLeftHandType == {lh_val}</hkparam>\n'
                            f'\t\t</hkobject>\n',
                        )
                    added_written += 2
                    def make_readied_2h(cond_id: str, to_state: int) -> str:
                        return (
                            "\t\t\t\t<hkobject>\n"
                            "\t\t\t\t\t<hkparam name=\"triggerInterval\">\n"
                            "\t\t\t\t\t\t<hkobject>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t</hkobject>\n"
                            "\t\t\t\t\t</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"initiateInterval\">\n"
                            "\t\t\t\t\t\t<hkobject>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitEventId\">-1</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"enterTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t\t<hkparam name=\"exitTime\">0.000000</hkparam>\n"
                            "\t\t\t\t\t\t</hkobject>\n"
                            "\t\t\t\t\t</hkparam>\n"
                            f"\t\t\t\t\t<hkparam name=\"transition\">{blend_id}</hkparam>\n"
                            f"\t\t\t\t\t<hkparam name=\"condition\">{cond_id}</hkparam>\n"
                            f"\t\t\t\t\t<hkparam name=\"eventId\">$eventID[{EVENT_TO_2H}]$</hkparam>\n"
                            f"\t\t\t\t\t<hkparam name=\"toStateId\">{to_state}</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"fromNestedStateId\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"toNestedStateId\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"priority\">0</hkparam>\n"
                            "\t\t\t\t\t<hkparam name=\"flags\">FLAG_IS_LOCAL_WILDCARD</hkparam>\n"
                            "\t\t\t\t</hkobject>"
                        )
                    wt_snippet = make_readied_2h(cond5_id, 5) + "\n" + make_readied_2h(cond6_id, 6)
                    write_vanilla(wt_oid, insert_before_param_close(wt_body, "transitions", wt_snippet))
                break

    return vanilla_written, added_written


def main() -> int:
    vanilla_root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(r"C:\Users\User\AppData\Local\Temp\vanilla_hkx")
    out_root = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).resolve().parent / "Nemesis_Engine" / "mod" / MOD_CODE

    if out_root.exists():
        shutil.rmtree(out_root)
    out_root.mkdir(parents=True, exist_ok=True)

    write_lf(
        out_root / "info.ini",
        "name=GripSwitch\n"
        "author=Metab0i\n"
        "site=https://github.com/Metab0i/Skyrim-GripSwitch\n"
        "auto=null\n",
    )

    total_v = 0
    total_a = 0
    for g in GRAPHS:
        v_xml = vanilla_root / f"{g}.xml"
        if not v_xml.exists():
            raise FileNotFoundError(f"Missing vanilla XML: {v_xml}")
        v_cnt, a_cnt = patch_graph(v_xml, out_root / g, g)
        total_v += v_cnt
        total_a += a_cnt
        print(f"  {g:28s}  vanilla_edits={v_cnt:2d}  added_nodes={a_cnt:2d}")

    print(f"Generated {out_root}: {total_v} vanilla edits, {total_a} added nodes ({total_v + total_a + 1} files total)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
