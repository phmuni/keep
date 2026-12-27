// Starts the game, or finds the one that is open, and connects VS Code to the debugger in the engine
// (src/scripting/debugger in Keep's sources), which speaks the Debug Adapter Protocol on a port of this machine.
const vscode = require('vscode');
const { spawn } = require('child_process');
const fs = require('fs');
const http = require('http');
const net = require('net');
const path = require('path');

const wait = milliseconds => new Promise(done => setTimeout(done, milliseconds));
const starting = new Map(); // the session of each game VS Code is not connected to yet; the others close with theirs

function freePort() {
  return new Promise((done, failed) => {
    const server = net.createServer().once('error', failed);
    server.listen(0, '127.0.0.1', () => {
      const { port } = server.address();
      server.close(() => done(port));
    });
  });
}

function answers(port) {
  return new Promise(done => {
    const socket = net.connect(port, '127.0.0.1');
    socket.once('connect', () => { socket.destroy(); done(true); });
    socket.once('error', () => done(false));
  });
}

function readJson(file) {
  try {
    return JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch {
    return undefined;
  }
}

function programOf(folder) {
  const name = (readJson(path.join(folder, 'project.json')) || {}).name;
  if (typeof name !== 'string' || !name)
    throw new Error(`${folder} is not the folder of a game: it has no project.json with a name. ` +
                    'Open the project\'s own folder, or give "program" in launch.json.');
  return path.join(folder, 'bin', name + (process.platform === 'win32' ? '.exe' : ''));
}

async function launch(session) {
  const { program, args = [] } = session.configuration;
  if (!fs.existsSync(program))
    throw new Error(`${program} is not there. A game with C++ has to be built first; for one in Lua, ` +
                    'use Update engine in the launcher.');
  const port = await freePort();
  const game = spawn(program, ['--lua-debugger', String(port), ...args], { cwd: path.dirname(program) });
  starting.set(game, session.id);
  const print = data => vscode.debug.activeDebugConsole.append(String(data));
  let problem = '';
  game.stdout.on('data', print);
  game.stderr.on('data', print);
  game.on('error', error => { problem = error.message; });
  game.on('exit', (code, signal) => {
    problem = problem || `the game ended (${signal || code}) before the debugger could connect`;
    if (code && !starting.has(game))
      print(`The game ended with ${code}\n`);
  });
  for (let i = 0; i < 600 && !problem; ++i) { // a first start compiles every shader
    if (await answers(port) && !problem)
      return port;
    await wait(50);
  }
  starting.delete(game);
  game.kill('SIGKILL');
  throw new Error(problem || 'the game did not open its debugger; is it of an older engine? Update engine in the ' +
                             'launcher brings the newest.');
}

// Asks the editor's server of a game that is open to start the debugger; its port, or nothing
function askForPort(editorPort) {
  return new Promise(done => {
    const request = http.request(
      { host: '127.0.0.1', port: editorPort, path: '/lua-debugger', method: 'POST', timeout: 5000 }, response => {
        let body = '';
        response.on('data', data => { body += data; });
        response.on('end', () => {
          try {
            done(JSON.parse(body).port);
          } catch {
            done(undefined);
          }
        });
      });
    request.on('timeout', () => request.destroy());
    request.on('error', () => done(undefined));
    request.end();
  });
}

async function attach(session) {
  const { editorPort, folder } = session.configuration;
  let ports = editorPort ? [editorPort] : [];
  if (!ports.length && folder) { // the port the launcher gave this project
    const found = /127\.0\.0\.1:(\d+)\/mcp/.exec(JSON.stringify(readJson(path.join(folder, '.mcp.json')) || {}));
    if (found)
      ports = [Number(found[1])];
  }
  if (!ports.length)
    ports = Array.from({ length: 10 }, (_, i) => 47621 + i); // the engine's own
  for (const port of ports) {
    const debuggerPort = await askForPort(port);
    if (debuggerPort)
      return debuggerPort;
  }
  throw new Error('No open game answered. Open it from the launcher, or press F5 with "Play and debug the scripts".');
}

// The games of a session, or of all of them, that no debugger closes
function killStarting(session) {
  for (const [game, id] of starting)
    if (!session || id === session.id) {
      starting.delete(game);
      game.kill('SIGKILL');
    }
}

function connected(session) {
  for (const [game, id] of starting)
    if (id === session.id)
      starting.delete(game);
}

exports.activate = context => {
  context.subscriptions.push(
    vscode.debug.onDidTerminateDebugSession(killStarting), // stopped while the game was still opening
    vscode.debug.registerDebugAdapterTrackerFactory('keep-lua', {
      createDebugAdapterTracker: session => ({ onDidSendMessage: () => connected(session) })
    }),
    vscode.debug.registerDebugConfigurationProvider('keep-lua', {
      resolveDebugConfiguration(folder, configuration) {
        if (!configuration.type) // F5 with no launch.json
          Object.assign(configuration, { type: 'keep-lua', request: 'launch', name: 'Play and debug the scripts' });
        return configuration;
      },
      resolveDebugConfigurationWithSubstitutedVariables(folder, configuration) {
        folder = folder || (vscode.workspace.workspaceFolders || [])[0];
        configuration.folder = folder && folder.uri.fsPath;
        if (configuration.request === 'launch' && !configuration.program) {
          try {
            configuration.program = programOf(configuration.folder || '');
          } catch (error) {
            vscode.window.showErrorMessage(error.message, { modal: true });
            return undefined;
          }
        }
        return configuration;
      }
    }),
    vscode.debug.registerDebugAdapterDescriptorFactory('keep-lua', {
      async createDebugAdapterDescriptor(session) {
        const port = await (session.configuration.request === 'attach' ? attach(session) : launch(session));
        return new vscode.DebugAdapterServer(port, '127.0.0.1');
      }
    }));
};

exports.deactivate = () => killStarting();
