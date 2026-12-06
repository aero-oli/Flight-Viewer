import { describe, expect, it } from 'vitest';
import { at, categoryColour, elapsed, latest, utcLabel, type Point } from './model';

describe('timeline data',()=>{
  it('interpolates across the date line using the short arc',()=>{
    const points:Point[]=[[0,10,179.9,18,9,22,0],[2,20,-179.9,20,11,24,0]];
    expect(at(points,1)?.slice(1,6)).toEqual([15,-180,19,10,23]);
  });
  it('does not bridge broken route segments or stale signals',()=>{
    expect(at([[0,1,1,2,0,3,0],[5,2,2,5,3,6,1]],3)).toBeUndefined();
    expect(latest([[0,9]],9)).toBeUndefined();
    expect(latest([[5,9],[6,8]],5)).toEqual([5,9]);
  });
  it('uses the same category colours wherever a mode is drawn',()=>{
    expect(categoryColour('AUTO')).toBe(categoryColour('AUTO'));
    expect(categoryColour('Unknown')).not.toBe(categoryColour('AUTO'));
  });
  it('labels UTC and unknown time explicitly',()=>{
    expect(utcLabel('2025-12-01T00:00:00Z',5)).toBe('2025-12-01 00:00:05 UTC');
    expect(utcLabel(null,0)).toBe('');
    expect(elapsed(3666)).toBe('01:01:06');
    expect(elapsed(null)).toBe('—');
  });
});
