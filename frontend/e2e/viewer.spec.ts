import { expect, test, type Page } from '@playwright/test';

async function bridge(page:Page, fallback=false){
  await page.addInitScript(forceFallback=>{
    if(forceFallback){
      const original=HTMLCanvasElement.prototype.getContext;
      HTMLCanvasElement.prototype.getContext=function(type:string,...args:unknown[]){
        if(type.startsWith('webgl'))return null;
        return Reflect.apply(original,this,[type,...args]);
      } as typeof original;
    }
    let id=0,phase='idle';
    const prefs={theme:'dark',speed:'1',rail:'320',online:false,tiles:'/tiles/test',maps:{},attributions:{},version:'0.1.0'};
    Object.defineProperty(window,'pywebview',{value:{api:{
      status:async()=>({id,phase,fraction:phase==='ready'?1:.4,name:'Flight space 航路.BIN',analysis_s:.032,error:''}),
      data:async()=>fetch('/fixture.json').then(r=>r.json()),
      choose:async()=>{id++;phase='loading';setTimeout(()=>{phase='ready';},300);},
      cancel:async()=>{phase='cancelled';},
      preferences:async()=>prefs,
      set_preference:async(key:string,value:string)=>Object.assign(prefs,{[key]:value}),
      export_state:async()=>({phase:'idle',message:''}),
      report_ready:async()=>undefined,
      save:async()=>undefined,
    }}});
  },fallback);
}

test('production desktop frontend opens, plays and explores an actual parsed BIN offline',async({page},testInfo)=>{
  const external:string[]=[],errors:string[]=[];
  page.on('request',request=>{if(!request.url().startsWith('http://127.0.0.1:4181/')&&!request.url().startsWith('blob:'))external.push(request.url());});
  page.on('pageerror',error=>errors.push(error.message));
  await bridge(page);
  await page.goto('/');
  await expect(page.getByText('Offline',{exact:true})).toBeVisible();
  await page.getByRole('button',{name:'Open log'}).click();
  await expect(page.locator('#file-name')).toHaveText('Flight space 航路.BIN');
  await expect(page.locator('#map')).toHaveAttribute('data-renderer','cesium');
  await expect(page.locator('#metrics')).toContainText('02:42');
  await page.getByLabel('Interval').selectOption({label:'Flight 2'});
  await expect(page.locator('#time-readout')).toHaveText('01:34 / 02:55');
  await page.getByRole('button',{name:'3D',exact:true}).click();
  await expect(page.getByRole('button',{name:'3D',exact:true})).toHaveAttribute('aria-pressed','true');
  await page.getByRole('button',{name:'Layers',exact:true}).click();
  await page.getByLabel('Ground projection').check();
  await page.getByRole('button',{name:'Layers',exact:true}).click();
  await page.getByLabel('Colour trajectory by').selectOption('climb');
  await expect(page.locator('#legend')).toContainText('Vertical speed');
  await page.getByRole('button',{name:'Play',exact:true}).click();
  await expect(page.getByRole('button',{name:'Pause',exact:true})).toBeVisible();
  await page.getByRole('button',{name:'Pause',exact:true}).click();
  await page.getByRole('button',{name:'Events',exact:true}).click();
  await page.getByRole('searchbox',{name:'Search events'}).fill('radio failsafe');
  await page.getByRole('button',{name:'02:27',exact:true}).click();
  await expect(page.locator('#time-readout')).toHaveText('02:27 / 02:55');
  await expect(page.locator('#absolute-time')).toContainText('UTC');
  await page.getByRole('button',{name:'Graphs',exact:true}).click();
  await page.getByLabel('Metric').selectOption('speed');
  const rect=await page.locator('#chart').boundingBox();
  expect(rect).not.toBeNull();
  if(rect) await page.mouse.click(rect.x+rect.width*.44,rect.y+rect.height*.45);
  await expect(page.locator('#time-readout')).not.toHaveText('02:27 / 02:55');
  await page.getByRole('button',{name:'Parameters',exact:true}).click();
  await page.getByRole('searchbox',{name:'Search parameters'}).fill('LOG_DISARMED');
  await expect(page.getByRole('cell',{name:'LOG_DISARMED'})).toBeVisible();
  const blocked=await page.evaluate(async()=>fetch('https://example.invalid/private-tile').then(()=>false,()=>true));
  expect(blocked).toBe(true);
  expect(external).toEqual([]);
  expect(errors).toEqual([]);
  await page.getByRole('button',{name:'Graphs',exact:true}).click();
  await page.screenshot({path:testInfo.outputPath('desktop.png')});
});

test('narrow layout supports WebGL fallback and light theme',async({page},testInfo)=>{
  await page.setViewportSize({width:412,height:860});
  await bridge(page,true);
  await page.goto('/');
  await page.getByRole('button',{name:'Choose a BIN file'}).click();
  await expect(page.locator('#map')).toHaveAttribute('data-renderer','plan');
  await expect(page.getByRole('button',{name:'3D',exact:true})).toBeDisabled();
  await page.getByRole('button',{name:'Settings'}).click();
  await page.getByLabel('Appearance').selectOption('light');
  await expect(page.locator('html')).toHaveAttribute('data-theme','light');
  await page.getByRole('button',{name:'Close settings'}).click();
  expect(await page.evaluate(()=>document.documentElement.scrollWidth)).toBe(412);
  await page.screenshot({path:testInfo.outputPath('narrow.png'),fullPage:true});
});
