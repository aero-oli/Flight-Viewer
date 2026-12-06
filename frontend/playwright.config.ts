import { defineConfig, devices } from '@playwright/test';

export default defineConfig({
  testDir:'./e2e',
  workers:1,
  timeout:40_000,
  reporter:[['list'],['html',{open:'never'}]],
  use:{baseURL:'http://127.0.0.1:4181',screenshot:'only-on-failure',trace:'retain-on-failure',
    ...devices['Desktop Chrome'],launchOptions:{args:['--use-gl=angle','--use-angle=swiftshader','--enable-unsafe-swiftshader']}},
  webServer:{command:'uv run --locked python -m tests.browser_server',cwd:'..',url:'http://127.0.0.1:4181',
    reuseExistingServer:!process.env.CI,timeout:45_000},
});
