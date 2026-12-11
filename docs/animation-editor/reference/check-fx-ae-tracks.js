async page=>{
  const checks=[],errors=[];page.on('pageerror',e=>errors.push(e.message));
  const ok=(v,n)=>{if(!v)throw Error(n);checks.push(n)};
  const clip=i=>page.locator('.ae-subtitle-clip[data-subtitle="'+i+'"]');
  await page.setViewportSize({width:1920,height:1040});await page.reload();await clip(0).waitFor();
  const algorithm=await page.evaluate(()=>{
    const pack=window.fxReference.packTracks;
    const touching=JSON.stringify(pack([{start:2,end:3},{start:0,end:1},{start:1,end:2}]))==='[[1,2,0]]';
    const nesting=pack([{start:0,end:10},{start:1,end:2},{start:2,end:3},{start:3,end:4}]).length===2;
    const simultaneous=pack([{start:0,end:1},{start:0,end:1},{start:0,end:1}]).length===3;
    let seed=104;const rand=()=>((seed=Math.imul(seed,1664525)+1013904223>>>0)/4294967296);
    let randomized=true;
    for(let c=0;c<100;c++){
      const intervals=Array.from({length:20},()=>{const start=Math.floor(rand()*20);return {start,end:start+1+Math.floor(rand()*8)}});
      const lanes=pack(intervals),peak=Math.max(...intervals.map(a=>intervals.filter(b=>b.start<=a.start&&a.start<b.end).length));
      if(lanes.length!==peak||lanes.some(lane=>lane.some((index,i)=>i>0&&intervals[lane[i-1]].end>intervals[index].start)))randomized=false;
    }
    return {touching,nesting,simultaneous,randomized};
  });
  Object.entries(algorithm).forEach(([name,result])=>ok(result,'interval packing '+name));
  ok(await page.locator('.ae-subtitle-lane').count()===1,'three sequential subtitles share one track');
  ok(await page.locator('.ae-subtitle-lane .ae-subtitle-clip').count()===3,'all subtitle blocks in shared track');
  ok(await page.locator('.ae-subtitle-clip[aria-expanded="true"]').count()===0,'blocks initially collapsed');
  await clip(0).click();ok(await page.locator('#aeLaneDetails0 #aeCueEditor').count()===1&&await page.locator('[data-proxy="positionX"]').isVisible(),'click block expands its animation properties');
  await page.locator('[data-proxy="positionX"]').fill('1080');await page.locator('#aeGraphButton').click();
  const h=await page.locator('#aeGraphHandle0').boundingBox(),before=await page.locator('#aeGraphReadout').textContent();
  await page.mouse.move(h.x+h.width/2,h.y+h.height/2);await page.mouse.down();await page.mouse.move(h.x+30,h.y+16,{steps:4});await page.mouse.up();
  const curve=await page.locator('#aeGraphReadout').textContent();ok(curve!==before,'shared-track subtitle curve editable');await page.locator('#aeGraphButton').click();
  const n=await page.locator('#positionTrack .diamond').count();await page.locator('#timelineAdd').click();
  await clip(1).click();ok(await page.locator('[data-proxy="positionX"]').inputValue()==='960','same-track subtitles retain independent transforms');
  ok(await page.locator('#positionTrack .diamond').count()===n,'same-track subtitles retain independent keys');
  await page.locator('[data-proxy="positionX"]').fill('820');await clip(0).click();
  ok(await page.locator('[data-proxy="positionX"]').inputValue()==='1080'&&await page.locator('#positionTrack .diamond').count()===n+1,'first subtitle edits restored');
  ok(await page.locator('#aeGraphReadout').textContent()===curve,'first subtitle curve restored');
  await page.locator('#aeTrackExample').selectOption('overlap');
  ok(await page.locator('.ae-subtitle-lane').count()===2,'overlapping intervals create second track');
  ok(await page.locator('[data-lane="0"] .ae-subtitle-clip').count()===2&&await page.locator('[data-lane="1"] .ae-subtitle-clip').count()===1,'later subtitle reuses free first track');
  await page.screenshot({path:'fx-animation-editor-ae-tracks-overlap.png',scale:'css'});
  await clip(1).click({position:{x:10,y:10}});
  ok(await page.locator('#aeLaneDetails1 #aeCueEditor').count()===1,'overlap subtitle expands on its own track');
  ok((await page.locator('#mainCaption').textContent()).includes('让每一道光被看见')&&await page.evaluate(()=>window.fxReference.time())<45.2,'select overlapping subtitle during shared time');
  ok(await page.locator('[data-proxy="positionX"]').inputValue()==='820','repacking preserves subtitle parameters');
  const oldDuration=await page.locator('#durationIn').inputValue(),key=await page.locator('#positionTrack .diamond').nth(1).boundingBox();
  await page.mouse.move(key.x+3,key.y+3);await page.mouse.down();await page.mouse.move(key.x+25,key.y+3,{steps:3});await page.mouse.up();
  ok(await page.locator('#durationIn').inputValue()!==oldDuration,'keyframe drag uses overlapping subtitle start');
  await clip(1).click();ok(await page.locator('.ae-subtitle-clip[aria-expanded="true"]').count()===0,'reclick block collapses properties');
  await page.locator('#aeTrackExample').selectOption('sequential');
  ok(await page.locator('.ae-subtitle-lane').count()===1,'tracks merge when overlap removed');
  await page.locator('#aeTimelineSearch').fill('our way');ok(await page.locator('.ae-subtitle-clip:visible').count()===1,'search filters clips inside shared track');
  await page.locator('#aeGraphButton').click();ok(await page.locator('.ae-subtitle-clip').evaluateAll(clips=>clips.every(c=>!c.hidden))&&await page.locator('#aeGraphRegion').isVisible(),'graph entry reveals selected clip and resets filtering');
  await page.locator('#aeGraphButton').click();await clip(1).click();
  await page.evaluate(()=>window.fxReference.seek(45.1));await page.getByRole('button',{name:'播放动画',exact:true}).click();await page.waitForTimeout(350);await page.getByRole('button',{name:'暂停动画',exact:true}).click();
  ok(await clip(1).getAttribute('aria-pressed')==='true'&&await page.locator('#positionX').inputValue()==='820','playback advances selection and loads corresponding parameters');
  ok(await page.locator('.pr-project').count()===0&&!await page.locator('[data-track="source"]').isVisible(),'project column and legacy global subtitle row remain removed');
  for(const width of [1600,1280,980,760,390]){
    await page.setViewportSize({width,height:width===390?844:1000});
    ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'no page overflow '+width);
  }
  await page.setViewportSize({width:1920,height:1040});await page.reload();await page.screenshot({path:'fx-animation-editor-ae-tracks.png',scale:'css'});
  await clip(0).click();await page.locator('#timelineBody').evaluate(e=>e.scrollTop=0);await page.screenshot({path:'fx-animation-editor-ae-tracks-expanded.png',scale:'css'});
  await page.reload();ok(errors.length===0,'no runtime errors');return {passed:checks.length,checks,errors};
}
