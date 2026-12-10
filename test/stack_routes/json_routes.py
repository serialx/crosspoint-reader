"""Qualify JSON-owner edges against the linked firmware."""
import re


def clipping_page(spec, frames, blocks, edges, instruction):
    page = 'xp_clipping_json_page'
    if page not in frames:
        return {}
    guard, = [name for name in frames if 'clippings_facade::with::' in name and '::xp_clipping_json_page::' in name]
    apply, = [name for name in frames if 'clippings::Store<' in name and name.endswith('>>::apply_remote')]
    old = 'xp_clippings_p18_apply_remote'
    guards = {edge['callee']: edge for edge in edges if edge['caller'] == old}
    assert len(guards) == 2
    for target, prior in guards.items():
        offset = 132 if 'lambda()#3' in target else 108
        # XpAppRuntime.render_owned_by_current_task_retire_p18 / render_lock.
        witness = re.search(rf'lw\s+(\w+),{offset}\(\w+\)\n[^\n]*\bjalr\s+\1\b', blocks[guard])
        assert witness, (guard, offset)
        edges.append(dict(caller=guard, callee=target, kind=prior['kind'],
                          source=prior['source'], mechanism=witness[0]))
    receipt = {}
    for label, row in spec['routes'].items():
        chain = row['segments']
        if old not in chain:
            continue
        i = chain.index(old)
        assert chain[i - 1].startswith('ClippingStoreFacade::applyRemote(')
        tail = chain[i + 1:i + 2]
        path = [chain[i - 2], page, guard]
        if not tail or tail[0] not in guards:
            path.append(apply)
        receipt[label] = [instruction(a, b) for a, b in zip(path, path[1:])]
        if tail and tail[0] not in guards:
            receipt[label].append(instruction(apply, tail[0]))
        chain[i - 1:i + 1] = path[1:]
    assert receipt
    return receipt


def bookmark_codec(spec, frames, instruction):
    if 'xp_store_input' not in frames:
        return {}
    receipt = {}
    reader = 'xp_core::json::reader::'
    select = reader + 'parse::<hifijson::SliceLexer, xp_ffi::json::Select>'
    string = reader + 'string::<xp_core::json::reader::Input<hifijson::SliceLexer>, xp_ffi::json::Select>'
    unit = reader + 'string_unit::<xp_core::json::reader::Input<hifijson::SliceLexer>>'
    lexical = [select, string, unit, 'core::str::converts::from_utf8']
    for label, row in spec['routes'].items():
        steps = row['segments']
        for i, old in enumerate(steps):
            if old in frames:
                continue
            tail = steps[i + 1:]
            if old.startswith('xp_ffi::app::bookmarks::encode::string::<'):
                args = old.split('::<', 1)[1]
                args = '::<xp_ffi::app::bookmarks::Error, &mut ' + args
                replacement = ['xp_core::json::write_string' + args, 'xp_core::json::write_content' + args]
            elif old.startswith('xp_ffi::app::bookmarks::number::'):
                names = {'float': 'format_float', 'integer': 'integer', 'append_integer': 'append_integer'}
                replacement = ['xp_core::json::number::' + names[n.split('::')[-1]] for n in steps[i:]]
                tail = []
            elif old.startswith('xp_ffi::app::bookmarks::json::elements::<'):
                # decode is inlined in read_bookmarks. Select the corresponding
                # typed value, number or full document validation continuation.
                if not tail:
                    replacement = ['xp_ffi::saved_json::parse', '<xp_ffi::json::Value>::parse', *lexical]
                elif tail[-1].endswith('::required'):
                    replacement = ['<xp_ffi::json::Value>::member', *lexical]
                    tail = []
                elif tail[-1].endswith('::parse_number::parse'):
                    replacement = ['xp_ffi::app::bookmarks::decode::unsigned', '<xp_ffi::json::Value>::coerced_number']
                    tail = []
                elif tail[-1].endswith('::json::member'):
                    replacement = ['<xp_ffi::json::Value>::member', *lexical]
                    tail = []
                else:
                    replacement = []
            else:
                continue
            changed = [steps[i - 1], *replacement, *tail[:1]]
            receipt[label] = [instruction(a, b) for a, b in zip(changed, changed[1:])]
            steps[i:] = replacement + tail
            break
    return receipt


def file_operations(spec, instruction):
    receipt = {}
    for label, row in spec['routes'].items():
        steps = row['segments']
        if 'ClippingStoreFacade::clippingAt(unsigned int, Clipping&)' in steps:
            i = steps.index('ClippingStoreFacade::clippingAt(unsigned int, Clipping&)')
            assert steps[i + 1] == 'xp_clippings_p18_copy_row'
            receipt[label] = [instruction(steps[i - 1], steps[i + 1])]
            del steps[i]
        elif 'xp_web_files' in steps:
            i = steps.index('xp_web_files')
            if steps[i + 1:i + 2] == ['<xp_ffi::web::Request>::book']:
                operation = 'delete_item' if label.startswith('web-delete-') else 'move_file'
                via = '<xp_ffi::web::Request>::' + operation
                receipt[label] = [instruction(steps[i], via), instruction(via, steps[i + 1])]
                steps.insert(i + 1, via)
    return receipt


def baseline_kind(rows, baseline, kind):
    if rows.keys() == baseline.keys():
        return kind
    # The old audit stopped at the DOM entry frame. Compare each new complete
    # continuation against that smaller bound, so growth still requires 800 B.
    roots = {r["root"] for r in rows.values()}
    assert len(roots) == 1 and set(baseline) == {"entry"}
    root, = roots
    if root == "xp_ffi::settings::wire::get_number":
        assert set(rows) == {"returning"}
    else:
        assert root in {"xp_store_input", "xp_store_output_finish", "xp_ffi::settings::wire::put"}
        assert set(rows) == {"returning", "fatal"}
    return "entry"
