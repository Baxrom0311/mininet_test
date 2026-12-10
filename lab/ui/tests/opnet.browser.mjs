// Optional real-browser suite for the OPNET Workbench. Needs the review server:
//   python -m lab.ui.tests.server   (from the repo root; serves the committed lab/web-react build)
//   NETLAB_BROWSER=/path/to/chrome node tests/opnet.browser.mjs
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {mkdir,readFile} from 'node:fs/promises'
import path from 'node:path'
const require=createRequire(import.meta.url)
const {chromium}=require(process.env.NETLAB_PLAYWRIGHT_MODULE || 'playwright')
const fixture=JSON.parse(await readFile(process.env.NETLAB_UI_FIXTURE || '/tmp/netlab-ui-fixture.json','utf8'))
const artifacts=process.env.NETLAB_UI_ARTIFACTS || '/tmp/netlab-opnet-browser'
const url=process.env.NETLAB_UI_URL || 'http://127.0.0.1:8765'
await mkdir(artifacts,{recursive:true})
const browser=await chromium.launch({executablePath:process.env.NETLAB_BROWSER || undefined,headless:true,args:['--no-sandbox','--disable-dev-shm-usage']})
const context=await browser.newContext({viewport:{width:1700,height:1000}}),page=await context.newPage(),errors=[]
page.on('pageerror',error=>errors.push(error.message))
page.on('console',message=>{if(message.type()==='error' && /React|Maximum update|unique.*key/i.test(message.text())) errors.push(message.text())})
const pause=ms=>new Promise(resolve=>setTimeout(resolve,ms))
async function until(condition,message){for(let i=0;i<150;i++){if(await condition())return;await pause(100)}throw new Error(message)}
async function step(name,fn){await fn();console.log('PASS '+name)}
const draft=()=>page.evaluate(()=>JSON.parse(localStorage.getItem('netlab.draft')))
const shot=name=>page.screenshot({path:path.join(artifacts,name+'.png')})
const bench=page.getByTestId('opnet-workbench')
const tab=name=>bench.getByRole('button',{name,exact:true}).click()
await page.addInitScript(project=>{
  const old=localStorage.getItem('netlab.draft')
  if(!sessionStorage.getItem('opnet-init')){localStorage.setItem('netlab.draft',JSON.stringify(project));sessionStorage.setItem('opnet-init','1')}
  localStorage.setItem('netlab.theme','"dark"');localStorage.setItem('netlab.opnet.tab','"scenarios"')
},fixture.project)
const scenario=Object.keys(fixture.project.scenarios)[0]
try {
  await step('open OPNET Workbench from the top bar; backend contract falls back to the labelled mock',async()=>{
    await page.goto(url);await page.getByRole('button',{name:'OPNET Workbench',exact:true}).click();await bench.waitFor()
    await bench.getByText('contract: mock',{exact:true}).waitFor()
    await bench.getByTestId('opnet-tree').getByText(scenario).waitFor();await shot('01-scenarios')
  })
  await step('Scenario Manager: duplicate, edit duration, difference report',async()=>{
    await bench.getByRole('button',{name:'Duplicate '+scenario}).click()
    const copy=scenario.slice(0,26)+'_copy'
    await until(async()=>Object.keys((await draft()).scenarios).includes(copy),'duplicate not stored')
    assert.deepEqual((await draft()).scenarios[copy],(await draft()).scenarios[scenario])
    await bench.getByRole('checkbox',{name:'select '+scenario,exact:true}).click();await bench.getByRole('checkbox',{name:'select '+copy,exact:true}).click()
    await bench.getByText('Scenarios are identical.').waitFor()
    await bench.getByRole('spinbutton',{name:'Duration of '+copy}).fill('20')
    await bench.getByTestId('opnet-diff').getByText('/duration',{exact:true}).waitFor();await shot('02-scenario-diff')
  })
  await step('Collect results through the existing /api/runs and see the results count',async()=>{
    const copy=scenario.slice(0,26)+'_copy'
    await page.request.post(`${url}/api/runs/ui_review/${fixture.cancel}/cancel`) // the fixture holds one run in the queue on purpose
    await bench.getByRole('button',{name:'Collect results '+copy}).click()
    await until(async()=>(await page.request.get(url+'/api/runs/ui_review')).json().then(r=>r.runs.some(x=>x.scenario_name===copy&&x.status==='done')),'run not done')
    await pause(600)
  })
  await step('Choose Statistics: tree, tri-state group, collection mode editor',async()=>{
    await tab('Choose Statistics')
    const tree=bench.getByTestId('opnet-stat-tree')
    await tree.getByText('Throughput',{exact:false}).first().waitFor()
    await tree.getByRole('checkbox').nth(1).click() // first stat of the first group
    await bench.getByTestId('opnet-mode').getByText('Mode in effect').waitFor()
    const d=await draft();assert.ok(Object.values(d.opnet.probes)[0].length>=1)
    await bench.getByRole('combobox',{name:'Capture mode'}).click();await page.getByRole('option',{name:'bucket (default)'}).click()
    await bench.getByRole('combobox',{name:'Bucket mode'}).click();await page.getByRole('option',{name:'max value'}).click()
    const probe=Object.values((await draft()).opnet.probes)[0][0]
    assert.equal(probe.mode.capture,'bucket');assert.equal(probe.mode.bucket,'max')
    await bench.getByRole('button',{name:'Expand IP'}).click();await shot('03-choose-statistics')
    assert.equal(await tree.getByText('planned').count()>0,true)
  })
  await step('Results Browser: vector graph, scalar table, compare scenarios',async()=>{
    await tab('Results Browser')
    await bench.getByTestId('opnet-run-list').getByRole('checkbox').first().waitFor()
    await bench.getByTestId('opnet-chart').locator('svg').first().waitFor();await shot('04-results-vector')
    await bench.getByRole('button',{name:'Scalar table'}).click()
    await bench.getByText('Scalar data').waitFor()
    assert.ok(await bench.locator('table tbody tr').count()>0)
    await bench.getByRole('button',{name:'Compare scenarios'}).click()
    const boxes=bench.getByTestId('opnet-run-list').getByRole('checkbox')
    for(let i=0;i<await boxes.count();i++) if(await boxes.nth(i).getAttribute('aria-checked')!=='true') {await boxes.nth(i).click();break}
    await bench.getByText(/Scalar comparison vs baseline/).waitFor();await shot('05-results-compare')
  })
  await step('Topology: fail / recover link and node, failure schedule applied to a scenario',async()=>{
    await tab('Topology')
    const link=Object.keys(fixture.project.links)[0]
    const fail=bench.getByTestId('opnet-fail')
    await fail.getByRole('checkbox',{name:new RegExp('^'+link+':')}).click()
    await fail.getByRole('button',{name:'Fail Selected Objects'}).click()
    await until(async()=>(await draft()).links[link].up===false,'link not failed')
    await fail.getByRole('button',{name:'Recover All Objects'}).click()
    await until(async()=>(await draft()).links[link].up!==false,'link not recovered')
    await bench.getByRole('textbox',{name:'New schedule name'}).fill('cut1');await bench.getByRole('button',{name:'New',exact:true}).click()
    const sch=bench.getByTestId('opnet-schedule')
    await sch.getByRole('combobox',{name:'Add target'}).click();await page.getByRole('option',{name:/^link /}).first().click();await sch.getByRole('button',{name:'Add',exact:true}).click()
    await sch.getByTestId('opnet-schedule-preview').waitFor()
    const before=(await draft()).scenarios[scenario].events.length
    await sch.getByRole('button',{name:'Apply',exact:true}).click()
    await until(async()=>(await draft()).scenarios[scenario].events.length>before,'events not added');await shot('06-topology')
  })
  await step('Attribute editor: promote, edit, default, reset, hide',async()=>{
    await tab('Attributes')
    await bench.getByRole('button',{name:'Links',exact:true}).click()
    const objs=bench.getByTestId('opnet-attr-objects');await objs.getByRole('checkbox').first().click()
    const table=bench.getByTestId('opnet-attr-table')
    await table.getByRole('button',{name:'Promote Data rate'}).click()
    assert.equal((await draft()).opnet.attrs.link.bw.promoted,true)
    await table.getByText('Promoted',{exact:true}).waitFor()
    const bw=table.getByRole('spinbutton',{name:'Data rate'});await bw.fill('42');await bw.blur()
    await until(async()=>Object.values((await draft()).links).some(l=>l.params.bw===42),'bw not applied')
    await table.locator('[data-attr="bw"]').getByRole('button',{name:'Set default'}).click()
    assert.equal((await draft()).opnet.attrs.link.bw.default,42)
    await table.getByRole('button',{name:'Hide Jitter'}).click();assert.equal(await table.locator('[data-attr="jitter"]').count(),0)
    await shot('07-attributes')
  })
  await step('Traffic: Application / Profile / Task config and deployment into a scenario',async()=>{
    await tab('Traffic')
    await bench.getByRole('button',{name:/^Add OPNET presets/}).click()
    await bench.getByText('Web Browsing (Heavy HTTP1.1)').first().waitFor();await shot('08-applications')
    await bench.getByRole('button',{name:'Task Config'}).click();await bench.getByRole('textbox',{name:'New task name'}).fill('login');await bench.getByRole('button',{name:'New',exact:true}).click()
    await bench.getByTestId('opnet-tasks').getByText('login').waitFor()
    await bench.getByRole('button',{name:'Profile Config'}).click();await bench.getByRole('textbox',{name:'New profile name'}).fill('engineer');await bench.getByRole('button',{name:'New',exact:true}).click()
    const prof=bench.getByTestId('opnet-profiles')
    await prof.getByRole('combobox',{name:'Add application to profile'}).click();await page.getByRole('option',{name:'Web Browsing (Light HTTP1.1)'}).click()
    await prof.getByText('Web Browsing (Light HTTP1.1)').waitFor();await shot('09-profile')
    await bench.getByRole('button',{name:'Deployment'}).click()
    const dep=bench.getByTestId('opnet-deploy')
    const hosts=Object.entries(fixture.project.devices).filter(([,d])=>d.type==='host').map(([n])=>n)
    await dep.getByRole('checkbox',{name:hosts[0]}).first().click();await dep.getByRole('checkbox',{name:hosts[1]}).last().click()
    const n0=(await draft()).scenarios[scenario].apps.length
    await dep.getByRole('button',{name:/^Deploy \(/}).click()
    await until(async()=>(await draft()).scenarios[scenario].apps.length>n0,'apps not deployed')
    assert.ok((await draft()).scenarios[scenario].apps.some(a=>a.id.startsWith('engineer_')));await shot('10-deploy')
  })
  await step('Palette: vendor/model categories, add Cisco 7507, default link model',async()=>{
    await tab('Palette')
    const before=Object.keys((await draft()).devices).length
    await bench.getByRole('button',{name:'Add CS_7507'}).click()
    await until(async()=>Object.keys((await draft()).devices).length===before+1,'device not added')
    assert.ok(Object.values((await draft()).devices).some(d=>d.config.opnet_model==='CS_7507'))
    await bench.getByRole('button',{name:'Link model PPP_DS1 (T1)'}).click()
    assert.equal((await draft()).opnet.link_model,'PPP_DS1');await shot('11-palette')
  })
  assert.deepEqual(errors,[])
  console.log('ALL OPNET BROWSER STEPS PASSED')
} catch(error) { await shot('failure').catch(()=>{}); console.error(error);process.exitCode=1 }
finally { await browser.close() }
