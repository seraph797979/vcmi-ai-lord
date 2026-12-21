// Smoke test: LangGraph builds and runs a state graph with a tool-calling node.
import { StateGraph, Annotation, START, END } from '@langchain/langgraph';

const State = Annotation.Root({
  turn: Annotation({ reducer: (a, b) => b ?? a, default: () => 0 }),
  log: Annotation({ reducer: (a, b) => [...a, ...b], default: () => [] }),
  task: Annotation({ reducer: (a, b) => b ?? a, default: () => null }),
});

const observe = (s) => {
  return { log: [`observe turn=${s.turn + 1}`] };
};

const think = (s) => {
  // stand-in for an LLM decision; deterministic so the smoke test is stable
  return {
    turn: s.turn + 1,
    task: { taskType: 'explore', targetX: 12, targetY: 15, reserveMovement: 100 },
    log: [`think turn=${s.turn + 1}`],
  };
};

const emitTask = (s) => {
  return { log: [`emit ${JSON.stringify(s.task)}`] };
};

const graph = new StateGraph(State)
  .addNode('observe', observe)
  .addNode('think', think)
  .addNode('emitTask', emitTask)
  .addEdge(START, 'observe')
  .addEdge('observe', 'think')
  .addEdge('think', 'emitTask')
  .addEdge('emitTask', END)
  .compile();

const out = await graph.invoke({ turn: 0 });
console.log('result =', JSON.stringify(out, null, 2));
console.log('SMOKE_OK');
