import copy
import json
import math
import pathlib
import re
import uuid

ROOT = pathlib.Path(__file__).parent


def validate(g, owners):
    def require(ok, message):
        if not ok:
            raise ValueError(message)

    def walk(v):
        if isinstance(v, float):
            require(math.isfinite(v), 'nonfinite number')
        elif isinstance(v, dict):
            for x in v.values(): walk(x)
        elif isinstance(v, list):
            for x in v: walk(x)
    walk(g)
    def unique(rows, key):
        ids = [r[key] for r in rows]
        require(all(isinstance(x, str) and x for x in ids), 'empty identity')
        require(len(ids) == len(set(ids)), 'duplicate identity')
        return dict(zip(ids, rows))
    uuid.UUID(g['group_uid'])
    sources = unique(g['sources'], 'source_uid')
    require(g['primary_source_uid'] in sources, 'missing primary source')
    for s in sources.values():
        uuid.UUID(s['source_uid'])
        require(type(s['start_ms']) is int and type(s['end_ms']) is int and 0 <= s['start_ms'] <= s['end_ms'], 'invalid source time')
    instances = unique(g['instances'], 'instance_uid')
    layers = unique(g['layers'], 'layer_uid')
    units = unique(g['units'], 'uid')
    nodes = unique(g['template']['base_snapshot']['nodes'], 'node_id')
    props = {n: unique(row['properties'], 'property_id') for n, row in nodes.items()}
    def prop(node, name):
        require(node in props and name in props[node], 'unresolved property')
        return props[node][name]
    for i in instances.values():
        require(i['source_uid'] in sources and i['template_node_id'] in nodes, 'bad instance reference')
        for o in i['overrides']: prop(o['node_id'], o['property_id'])
    for l in layers.values():
        require(l['instance_uid'] in instances and l['template_node_id'] in nodes, 'bad layer reference')
    for u in units.values():
        require(u['source_uid'] in sources, 'bad unit source')
        s = sources[u['source_uid']]
        require(type(u['start_ms']) is int and type(u['end_ms']) is int and s['start_ms'] <= u['start_ms'] <= u['end_ms'] <= s['end_ms'], 'bad unit time')
        b = s['text'].encode('utf-8')
        for span in [u['span_utf8']] + [r['span_utf8'] for r in u['reading_spans']]:
            a, z = span
            require(type(a) is int and type(z) is int and 0 <= a <= z <= len(b), 'bad span range')
            b[:a].decode('utf-8'); b[:z].decode('utf-8')
    for k in g['keyframes']:
        p = prop(k['node_id'], k['property_id'])
        require(k['layer_uid'] in layers, 'bad keyframe layer')
        require(type(k['value']) in (int, float), 'bad keyframe numeric type')
        require(p.get('minimum', -math.inf) <= k['value'] <= p.get('maximum', math.inf), 'property out of range')
        t = k['time']; require(t['source_uid'] in sources, 'bad anchor source')
        require(type(t['offset_ms']) is int, 'bad time offset')
        require(t['anchor'] in ('source.start','source.end','unit.start','unit.end'), 'bad anchor')
        if t['anchor'].startswith('unit.'):
            require(t.get('unit_uid') in units and units[t['unit_uid']]['source_uid'] == t['source_uid'], 'bad anchor unit')
    require(g['random']['algorithm'] == 'pcg32-v1', 'unknown random algorithm')
    for key, maximum in [('seed', 2**64-1), ('stream', 2**63-1)]:
        v = g['random'][key]
        require(isinstance(v,str) and re.fullmatch(r'0|[1-9][0-9]*',v) and int(v) <= maximum, 'bad random '+key)
    out = g['generation']['output_uids']
    require(len(out) == len(set(out)), 'duplicate output UID')
    for x in out: uuid.UUID(x)
    require(len(owners) == len(out) and {o['output_uid'] for o in owners} == set(out), 'incomplete ownership')
    for o in owners:
        require(o['group_uid'] == g['group_uid'] and o['source_uid'] in sources and o['instance_uid'] in instances and o['layer_uid'] in layers, 'bad output owner')
        require(layers[o['layer_uid']]['instance_uid'] == o['instance_uid'] and instances[o['instance_uid']]['source_uid'] == o['source_uid'], 'inconsistent output owner')


if __name__ == '__main__':
    g = json.loads((ROOT/'contract-v1.sample.json').read_text(encoding='utf-8'))
    owners=[]
    for line in (ROOT/'source-and-generated.sample.ass').read_text(encoding='utf-8-sig').splitlines():
        if ',fx.animation.output,e' in line:
            raw=line.split(',fx.animation.output,e',1)[1]
            owners.append(json.loads(re.sub(r'#([0-9A-Fa-f]{2})',lambda m:chr(int(m[1],16)),raw)))
    validate(g,owners)
    mutations={
        'seed_overflow': lambda d,o:d['random'].update(seed=str(2**64)),
        'stream_overflow': lambda d,o:d['random'].update(stream=str(2**63)),
        'unknown_property': lambda d,o:d['keyframes'][0].update(property_id='missing'),
        'unknown_node': lambda d,o:d['keyframes'][0].update(node_id='missing'),
        'unknown_layer': lambda d,o:d['keyframes'][0].update(layer_uid='missing'),
        'unknown_source': lambda d,o:d['keyframes'][0]['time'].update(source_uid='missing'),
        'unknown_unit': lambda d,o:d['keyframes'][0]['time'].update(anchor='unit.start',unit_uid='missing'),
        'missing_primary': lambda d,o:d.update(primary_source_uid='missing'),
        'bad_ownership': lambda d,o:o[0].update(source_uid=d['sources'][1]['source_uid']),
        'missing_ownership': lambda d,o:o.pop(),
        'utf8_mid_character': lambda d,o:d['units'][0].update(span_utf8=[1,6]),
        'nonfinite': lambda d,o:d['keyframes'][0].update(value=float('nan')),
        'reversed_time': lambda d,o:d['sources'][0].update(end_ms=0),
        'fractional_offset': lambda d,o:d['keyframes'][0]['time'].update(offset_ms=0.5),
    }
    results=[]
    for name, mutate in mutations.items():
        d,o=copy.deepcopy(g),copy.deepcopy(owners);mutate(d,o)
        try: validate(d,o)
        except (ValueError,KeyError,TypeError) as e: results.append({'case':name,'rejected':True,'reason':str(e)})
        else: raise AssertionError('accepted invalid fixture: '+name)
    result={'valid_sample_accepted':True,'invalid_samples_rejected':len(results),'cases':results,'scope':'data-only candidate contract, not app roundtrip'}
    (ROOT/'contract-validation-results.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in result.items() if k!='cases'}))
