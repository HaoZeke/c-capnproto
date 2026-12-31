(function registerCCapnprotoTools() {
  if (typeof navigator === "undefined") return;
  const modelContext = navigator.modelContext;
  if (!modelContext || typeof modelContext.registerTool !== "function") return;

  const pages = [
    { slug: "index", title: "Overview", url: "/", markdown: "/index.md" },
    { slug: "install", title: "Install", url: "/install.html", markdown: "/install.md" },
    { slug: "tutorial", title: "Tutorial", url: "/tutorial.html", markdown: "/tutorial.md" },
    { slug: "usage", title: "Usage", url: "/usage.html", markdown: "/usage.md" },
    { slug: "wire", title: "Wire", url: "/wire.html", markdown: "/wire.md" },
    { slug: "interop", title: "Interop", url: "/interop.html", markdown: "/interop.md" },
    { slug: "rpc", title: "RPC", url: "/rpc.html", markdown: "/rpc.md" },
    { slug: "reference", title: "Reference", url: "/reference.html", markdown: "/reference.md" },
    { slug: "parity", title: "Parity", url: "/parity.html", markdown: "/parity.md" },
    { slug: "contributing", title: "Contributing", url: "/contributing.html", markdown: "/contributing.md" },
    { slug: "citing", title: "Citing and badges", url: "/citing.html", markdown: "/citing.md" },
  ];

  const endpoints = {
    index: "/llms.txt",
    fullReference: "/llms-full.txt",
    skill: "/.well-known/agent-skills/c-capnproto/SKILL.md",
    skillIndex: "/.well-known/agent-skills/index.json",
    apiCatalog: "/.well-known/api-catalog",
    codemeta: "/codemeta.json",
    citationCff: "/CITATION.cff",
  };

  function register(tool) {
    try {
      modelContext.registerTool(tool);
    } catch (_error) {
      return;
    }
  }

  register({
    name: "c_capnproto_list_pages",
    description: "List c-capnproto documentation chapters, Markdown mirrors, and machine-readable metadata endpoints.",
    inputSchema: { type: "object", properties: {}, additionalProperties: false },
    annotations: { readOnlyHint: true, idempotentHint: true, openWorldHint: false },
    async execute() {
      return {
        project: "c-capnproto",
        origin: window.location.origin,
        pages,
        endpoints,
      };
    },
  });

  register({
    name: "c_capnproto_read_markdown",
    description: "Read a c-capnproto documentation page as clean Markdown from this site.",
    inputSchema: {
      type: "object",
      properties: {
        slug: {
          type: "string",
          description: "Page slug such as install, tutorial, usage, wire, rpc, reference, or index.",
        },
      },
      additionalProperties: false,
    },
    annotations: { readOnlyHint: true, idempotentHint: true, openWorldHint: false },
    async execute(args) {
      const slug = typeof args?.slug === "string" ? args.slug.trim().toLowerCase() : "index";
      const match = pages.find((entry) => entry.slug === slug);
      const target = match ? match.markdown : "/llms.txt";
      const response = await fetch(target, { headers: { Accept: "text/markdown" } });
      if (!response.ok) {
        return { error: `HTTP ${response.status}`, url: target };
      }
      return {
        url: new URL(target, window.location.origin).toString(),
        markdown: await response.text(),
      };
    },
  });

  register({
    name: "c_capnproto_get_citation",
    description: "Fetch verified CITATION.cff and CodeMeta JSON metadata for c-capnproto.",
    inputSchema: { type: "object", properties: {}, additionalProperties: false },
    annotations: { readOnlyHint: true, idempotentHint: true, openWorldHint: false },
    async execute() {
      const [cffResp, metaResp] = await Promise.all([
        fetch("/CITATION.cff"),
        fetch("/codemeta.json"),
      ]);
      return {
        citationCff: cffResp.ok ? await cffResp.text() : null,
        codemeta: metaResp.ok ? await metaResp.json() : null,
      };
    },
  });
})();
