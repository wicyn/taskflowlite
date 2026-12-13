import { execFileSync } from 'node:child_process'
import { mkdirSync, writeFileSync } from 'node:fs'
import { snippets } from '../src/snippets.js'
import { generateCpp, sample } from '../src/graph.js'

const build = '../build/website-cpp'
mkdirSync(build, { recursive:true })
const files = ['graph','async','coroutine','generated']
const programs = [...snippets, generateCpp(sample())]
files.forEach((name,index) => writeFileSync(`${build}/${name}.cpp`, programs[index]))
const run = (command,...args) => execFileSync(command,args,{ stdio:'inherit' })
run('cmake','-S','tests/cpp','-B',build,'-DCMAKE_BUILD_TYPE=Release')
run('cmake','--build',build,'--config','Release','--parallel','3')
run('ctest','--test-dir',build,'-C','Release','--output-on-failure','--no-tests=error')
