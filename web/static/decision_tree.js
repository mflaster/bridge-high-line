// Expand / Collapse Controls
const expandAllBtn = document.getElementById('expandAllBtn');
const collapseAllBtn = document.getElementById('collapseAllBtn');

const TREE_NODE_WIDTH = 176;
const TREE_NODE_HEIGHT = 84;

let treeCameraMode = 'fit'; // 'fit' | 'node' | 'manual'
let lastObservedViewportWidth = 0;
let lastObservedViewportHeight = 0;

function closeAllNodePopovers(exceptCard = null) {
  if (!treeHtmlOverlay || typeof treeHtmlOverlay.querySelectorAll !== 'function') return;
  const openCards = treeHtmlOverlay.querySelectorAll('.tree-node-card.popover-open');
  openCards.forEach(c => {
    if (c !== exceptCard) {
      c.classList.remove('popover-open');
    }
  });
}

function initializeCollapsedDefaults(node, depth = 0) {
  if (!node) return;
  if (node._collapsed === undefined) {
    if (node.collapsed !== undefined) {
      node._collapsed = node.collapsed;
    } else {
      const isContainerRoot = (depth === 0 && (!node.trick || node.trick === '') && node.children && node.children.length > 1);
      node._collapsed = isContainerRoot ? false : true;
    }
  }
  if (Array.isArray(node.children)) {
    node.children.forEach(c => initializeCollapsedDefaults(c, depth + 1));
  }
}

function chooseBestChildIndex(node) {
  if (!node || !Array.isArray(node.children) || node.children.length === 0) return -1;
  if (activeTracedNodeSet) {
    const tracedIdx = node.children.findIndex(c => activeTracedNodeSet.has(c));
    if (tracedIdx !== -1) return tracedIdx;
  }
  let bestIdx = 0;
  let bestIsSuccess = !node.children[0].failure;
  let bestDeals = (node.children[0].success_boards || 0) + (node.children[0].failure_boards || 0) ||
                  (Array.isArray(node.children[0].boards) ? node.children[0].boards.length : 0);
  for (let i = 1; i < node.children.length; i++) {
    const ch = node.children[i];
    const isSuccess = !ch.failure;
    const deals = (ch.success_boards || 0) + (ch.failure_boards || 0) ||
                  (Array.isArray(ch.boards) ? ch.boards.length : 0);
    if ((isSuccess && !bestIsSuccess) ||
        (isSuccess === bestIsSuccess && deals > bestDeals)) {
      bestIdx = i;
      bestIsSuccess = isSuccess;
      bestDeals = deals;
    }
  }
  return bestIdx;
}

function pickRepresentativeLeaf(startNode, expandPath = false) {
  let leaf = startNode;
  while (leaf && leaf.children && leaf.children.length > 0) {
    if (expandPath) {
      leaf._collapsed = false;
    }
    const chosenIdx = chooseBestChildIndex(leaf);
    if (chosenIdx < 0) break;
    leaf = leaf.children[chosenIdx];
  }
  if (leaf && expandPath) {
    leaf._collapsed = false;
  }
  return leaf;
}

function fitTreeTopAnchored(rootNode = currentTreeData) {
  if (!rootNode) return;
  let minX = Infinity;
  let maxX = -Infinity;
  let minY = Infinity;
  let maxY = -Infinity;

  if (Array.isArray(rootNode._boxes) && rootNode._boxes.length > 0) {
    for (const b of rootNode._boxes) {
      if (b.xMin < minX) minX = b.xMin;
      if (b.xMax > maxX) maxX = b.xMax;
      if (b.yMin < minY) minY = b.yMin;
      if (b.yMax > maxY) maxY = b.yMax;
    }
  } else if (rootNode._x !== undefined && rootNode._y !== undefined) {
    minX = rootNode._x;
    maxX = rootNode._x + TREE_NODE_WIDTH;
    minY = rootNode._y;
    maxY = rootNode._y + TREE_NODE_HEIGHT;
  } else {
    minX = 0;
    maxX = TREE_NODE_WIDTH;
    minY = 0;
    maxY = TREE_NODE_HEIGHT;
  }

  const treeWidth = Math.max(TREE_NODE_WIDTH, maxX - minX);
  const viewportWidth = treeViewport ? (treeViewport.clientWidth || treeViewport.offsetWidth || 800) : 800;
  const sidePad = 24;
  const topPad = 20;

  let targetZoom = 1.0;
  if (viewportWidth > sidePad * 2 && treeWidth > 0) {
    targetZoom = Math.min(1.0, (viewportWidth - sidePad * 2) / treeWidth);
  }
  zoomLevel = Math.max(0.3, Math.min(3.0, targetZoom));
  panX = (viewportWidth - treeWidth * zoomLevel) / 2 - minX * zoomLevel;
  panY = topPad - minY * zoomLevel;
  treeCameraMode = 'fit';
  updateTransform();
}

function setAllCollapsed(node, isCollapsed) {
  if (isCollapsed) {
    const isContainerRoot = (node._depth === 0 && (!node.trick || node.trick === '') && node.children && node.children.length > 1);
    node._collapsed = isContainerRoot ? false : true;
  } else {
    node._collapsed = false;
  }
  if (node.children) {
    node.children.forEach(c => setAllCollapsed(c, isCollapsed));
  }
}

if (expandAllBtn) {
  expandAllBtn.addEventListener('click', () => {
    if (currentTreeData) {
      setAllCollapsed(currentTreeData, false);
      renderDecisionTree(currentTreeData, false);
    }
  });
}

if (collapseAllBtn) {
  collapseAllBtn.addEventListener('click', () => {
    if (currentTreeData) {
      setAllCollapsed(currentTreeData, true);
      renderDecisionTree(currentTreeData, false);
    }
  });
}

function collapseSubtree(n) {
  if (!n) return;
  n._collapsed = true;
  if (n.children && n.children.length > 0) {
    n.children.forEach(c => collapseSubtree(c));
  }
}

function attachParentPointers(node, parent = null) {
  if (!node) return;
  node._parent = parent;
  if (node.children && node.children.length > 0) {
    node.children.forEach(c => attachParentPointers(c, node));
  }
}

function setTraceHandError(msg) {
  if (!traceHandError) return;
  if (msg) {
    traceHandError.textContent = msg;
    traceHandError.classList.remove('hidden');
  } else {
    traceHandError.textContent = '';
    traceHandError.classList.add('hidden');
  }
}

function updateSampleHandCardsSelection() {
  [sampleHandsGrid, compareLinesResults].forEach(container => {
    if (!container) return;
    const cards = container.querySelectorAll('.sample-deal-card');
    cards.forEach(card => {
      const bId = card.dataset.boardId !== undefined ? parseInt(card.dataset.boardId, 10) : null;
      card.classList.toggle('traced-deal-card', activeTracedBoardId !== null && bId === activeTracedBoardId);
    });
  });
}

function clearTracedHandStateOnly() {
  activeTracedBoardId = null;
  activeTracedDeal = null;
  activeTracedNodeSet = null;
  if (clearTraceHandBtn) clearTraceHandBtn.classList.add('hidden');
  setTraceHandError('');
  updateSampleHandCardsSelection();
}

function clearTracedHand(rerender = true) {
  clearTracedHandStateOnly();
  if (traceHandInput) traceHandInput.value = '';
  if (rerender && currentTreeData) {
    expandAndInspectNode(currentTreeData, currentTreeData, null, false, { isInitialSolve: true });
  } else {
    updateDealSvg();
  }
}

function findDealByBoardId(boardId) {
  if (!currentSolveData) return null;
  if (boardId === -1 && currentSolveData.actual_hand) {
    return currentSolveData.actual_hand;
  }
  const lists = [
    currentSolveData.all_hands,
    currentSolveData.sample_hands,
    currentSolveData.failure_sample_hands
  ];
  for (const list of lists) {
    if (Array.isArray(list)) {
      const found = list.find(d => d && d.board_id === boardId);
      if (found) return found;
    }
  }
  return null;
}

function findLeafForBoard(node, boardId) {
  if (!node) return null;
  const isLeaf = !node.children || node.children.length === 0;
  const hasBoard = Array.isArray(node.boards) && node.boards.includes(boardId);
  if (isLeaf && hasBoard) {
    return node;
  }
  if (node.children && node.children.length > 0) {
    for (const child of node.children) {
      const found = findLeafForBoard(child, boardId);
      if (found) return found;
    }
  }
  if (hasBoard) {
    return node;
  }
  return null;
}

function traceHandByNumber(rawInput, switchTab = true) {
  if (!currentSolveData || !currentTreeData) {
    setTraceHandError('Solve a deal first to trace a hand.');
    return false;
  }
  const cleaned = String(rawInput !== undefined && rawInput !== null ? rawInput : '').replace(/^#/, '').trim();
  const handNum = parseInt(cleaned, 10);
  const totalBoards = currentSolveData.total_boards || 1;
  const maxHandNum = Math.max(
    totalBoards,
    Array.isArray(currentSolveData.all_hands)
      ? currentSolveData.all_hands.length
      : 0
  );
  const minHandNum = currentSolveData.actual_hand ? 0 : 1;
  if (!cleaned || isNaN(handNum) || handNum < minHandNum || handNum > maxHandNum) {
    setTraceHandError(`Enter a hand number between ${minHandNum} and ${maxHandNum}.`);
    return false;
  }

  const boardId = handNum - 1;
  attachParentPointers(currentTreeData);
  const leaf = findLeafForBoard(currentTreeData, boardId);
  if (!leaf) {
    setTraceHandError(`Hand #${handNum} was not found in the decision tree.`);
    return false;
  }

  const pathToLeaf = [];
  let curr = leaf;
  while (curr) {
    pathToLeaf.unshift(curr);
    curr = curr._parent;
  }

  for (let i = 0; i < pathToLeaf.length; i++) {
    const current = pathToLeaf[i];
    current._collapsed = false;
    if (current.children && current.children.length > 0) {
      const nextInPath = pathToLeaf[i + 1];
      current.children.forEach(child => {
        if (child !== nextInPath) {
          collapseSubtree(child);
        }
      });
    }
  }

  if (activeTracedBoardId !== boardId) {
    emitSentryMetricCount('trace_board_used', 1, { hand_num: handNum });
  }
  activeTracedBoardId = boardId;
  activeTracedDeal = findDealByBoardId(boardId);
  activeTracedNodeSet = new Set(pathToLeaf);
  currentCenteredNode = leaf;

  if (traceHandInput) traceHandInput.value = String(handNum);
  if (clearTraceHandBtn) clearTraceHandBtn.classList.remove('hidden');
  setTraceHandError('');
  updateSampleHandCardsSelection();

  if (switchTab) {
    activateTab('tree');
  }
  if (typeof setInspectorCollapsed === 'function') {
    setInspectorCollapsed(false);
  } else if (treeInspectorPanel) {
    treeInspectorPanel.classList.remove('collapsed');
  }

  renderDecisionTree(currentTreeData, false);

  // Center the branch in the tree viewport
  const midNode = pathToLeaf[Math.floor(pathToLeaf.length / 2)] || leaf;
  centerNodeInTree(midNode, null, false);
  currentCenteredNode = leaf;
  updateCenteredNodeHighlight();

  showNodeInspector(leaf, leaf);
  return true;
}

if (traceHandBtn) {
  traceHandBtn.addEventListener('click', () => {
    traceHandByNumber(traceHandInput ? traceHandInput.value : '');
  });
}

if (traceHandInput) {
  traceHandInput.addEventListener('keydown', (e) => {
    if (e.key === 'Enter') {
      e.preventDefault();
      traceHandByNumber(traceHandInput.value);
    }
  });
}

if (clearTraceHandBtn) {
  clearTraceHandBtn.addEventListener('click', () => {
    clearTracedHand(true);
  });
}

function expandAndInspectNode(targetNode, rootNode, clickEvent = null, switchTab = false, options = {}) {
  if (!rootNode || !targetNode) return;
  const isInitialSolve = Boolean(options && options.isInitialSolve);
  attachParentPointers(rootNode);

  if (activeTracedNodeSet && !activeTracedNodeSet.has(targetNode)) {
    clearTracedHandStateOnly();
  }

  if (isInitialSolve) {
    initializeCollapsedDefaults(rootNode, 0);
  }

  // Build path from rootNode to targetNode using _parent pointers
  const pathToTarget = [];
  let curr = targetNode;
  while (curr) {
    pathToTarget.unshift(curr);
    curr = curr._parent;
  }

  // Ensure ancestors along pathToTarget are expanded without collapsing sibling branches
  for (let i = 0; i < pathToTarget.length - 1; i++) {
    pathToTarget[i]._collapsed = false;
  }

  // Pick representative leaf for the inspector; only auto-expand path on initial solve
  const leaf = pickRepresentativeLeaf(targetNode, isInitialSolve);

  currentCenteredNode = targetNode;

  const compactViewport = (typeof isCompactInspectorViewport === 'function')
    ? isCompactInspectorViewport()
    : false;
  const shouldOpenInspector = !(isInitialSolve && compactViewport);

  // Update inspector visibility before measuring viewport dimensions so camera framing has fresh clientWidth
  if (typeof setInspectorCollapsed === 'function') {
    setInspectorCollapsed(!shouldOpenInspector);
  } else if (treeInspectorPanel) {
    treeInspectorPanel.classList.toggle('collapsed', !shouldOpenInspector);
  }

  // Re-render decision tree layout
  renderDecisionTree(rootNode, false);

  // Show line inspector for the reached leaf (without auto-opening #proposeLineBar on initial solve)
  showNodeInspector(leaf, targetNode, {
    autoSelectTrick: !isInitialSolve,
    openInspector: shouldOpenInspector
  });

  if (isInitialSolve) {
    fitTreeTopAnchored(rootNode);
  } else {
    centerNodeInTree(targetNode, clickEvent, switchTab);
  }
}

function centerNodeInTree(node, clickEvent = null, switchTab = false) {
  if (!node) return;
  currentCenteredNode = node;

  if (switchTab) {
    activateTab('tree');
  }

  let p = node._parent;
  let needRerender = false;
  while (p) {
    if (p._collapsed) {
      p._collapsed = false;
      needRerender = true;
    }
    p = p._parent;
  }

  const root = currentTreeData || getRoot(node);
  if (needRerender || node._x === undefined || node._y === undefined) {
    if (root) renderDecisionTree(root, false);
  } else {
    updateCenteredNodeHighlight();
  }

  if (node._x === undefined || node._y === undefined) return;

  const nodeCenterX = node._x + TREE_NODE_WIDTH / 2;
  const nodeCenterY = node._y + TREE_NODE_HEIGHT / 2;

  const viewportWidth = treeViewport ? (treeViewport.clientWidth || treeViewport.offsetWidth || 800) : 800;
  const viewportHeight = treeViewport ? (treeViewport.clientHeight || treeViewport.offsetHeight || 600) : 600;

  let targetX = viewportWidth / 2;
  let targetY = viewportHeight / 2;

  if (clickEvent && treeViewport && typeof clickEvent.clientX === 'number' && typeof clickEvent.clientY === 'number') {
    const nodeLeft = panX + node._x * zoomLevel;
    const nodeTop = panY + node._y * zoomLevel;
    const nodeRight = nodeLeft + TREE_NODE_WIDTH * zoomLevel;
    const nodeBottom = nodeTop + TREE_NODE_HEIGHT * zoomLevel;
    const margin = 8;
    if (nodeLeft >= margin && nodeRight <= viewportWidth - margin &&
        nodeTop >= margin && nodeBottom <= viewportHeight - margin) {
      updateCenteredNodeHighlight();
      return;
    }
    const rect = treeViewport.getBoundingClientRect();
    if (rect &&
        clickEvent.clientX >= rect.left && clickEvent.clientX <= rect.right &&
        clickEvent.clientY >= rect.top && clickEvent.clientY <= rect.bottom) {
      targetX = clickEvent.clientX - rect.left;
      targetY = clickEvent.clientY - rect.top;
    }
  }

  panX = targetX - (nodeCenterX * zoomLevel);
  panY = targetY - (nodeCenterY * zoomLevel);
  treeCameraMode = 'node';

  updateTransform();
}

function getRoot(node) {
  let curr = node;
  while (curr && curr._parent) {
    curr = curr._parent;
  }
  return curr;
}

function updateCenteredNodeHighlight() {
  if (treeHtmlOverlay && typeof treeHtmlOverlay.querySelectorAll === 'function') {
    const htmlCards = treeHtmlOverlay.querySelectorAll('.node-card');
    htmlCards.forEach(c => c.classList.remove('centered-node'));
  }
  if (treeRootGroup && typeof treeRootGroup.querySelectorAll === 'function') {
    const svgCards = treeRootGroup.querySelectorAll('.node-card');
    svgCards.forEach(c => c.classList.remove('centered-node'));
  }
  if (currentCenteredNode && currentCenteredNode._cardEl) {
    currentCenteredNode._cardEl.classList.add('centered-node');
  } else if (currentCenteredNode && currentCenteredNode._svgRect) {
    currentCenteredNode._svgRect.classList.add('centered-node');
  }
}

function getNodeFillProportions(node) {
  if (!node) return { dealFrac: 1, failFrac: 0 };
  const total = (node.total_boards !== undefined && node.total_boards > 0)
    ? node.total_boards
    : (currentSolveData && currentSolveData.total_boards > 0 ? currentSolveData.total_boards : 0);
  if (node.failure) {
    const fails = Math.max(
      0,
      node.failure_boards !== undefined ? node.failure_boards : (node.covered_boards || 0)
    );
    const rawDealFrac = total > 0 ? Math.min(1, Math.max(0, fails / total)) : 1;
    const dealFrac = 0.10 + 0.90 * rawDealFrac;
    return { dealFrac, failFrac: 1 };
  }
  const wins = Math.max(
    0,
    node.success_boards !== undefined ? node.success_boards : (node.covered_boards || 0)
  );
  const fails = Math.max(0, node.failure_boards || 0);
  const reaching = wins + fails;
  const rawDealFrac = total > 0 ? Math.min(1, Math.max(0, reaching / total)) : 1;
  const dealFrac = 0.10 + 0.90 * rawDealFrac;
  const failFrac = (reaching > 0 && fails > 0)
    ? Math.min(1, Math.max(0, fails / reaching))
    : 0;
  return { dealFrac, failFrac };
}

// Drag threshold tracking to distinguish clicks from pan drags
let mouseDragStartX = 0;
let mouseDragStartY = 0;
let hasMouseDragged = false;
let mouseDragResetTimeout = null;

// Decision Tree Rendering (SVG Bezier links + HTML cards & edge pills overlay)
function renderDecisionTree(rootNode, resetView = false) {
  if (treeRootGroup) {
    treeRootGroup.innerHTML = '';
  }
  if (treeHtmlOverlay) {
    treeHtmlOverlay.innerHTML = '';
  }
  updateTransform();

  let popoverCounter = 0;

  attachParentPointers(rootNode);

  // Calculate layout coordinates recursively using vertical contour packing
  const nodeWidth = TREE_NODE_WIDTH;
  const nodeHeight = TREE_NODE_HEIGHT;
  const siblingGap = 20;
  const verticalPad = 16;

  function getEdgeLabelWidth(child) {
    if (!child || !child.condition) return 0;
    let condText = child.condition;
    if (condText.startsWith('after ')) {
      condText = condText.substring(6);
    }
    if (typeof formatCardTokensForFrontend === 'function') {
      condText = formatCardTokensForFrontend(condText);
    }
    return Math.max(58, condText.length * 7 + 20);
  }

  function shiftSubtree(node, dx) {
    if (!node || dx === 0) return;
    node._x += dx;
    if (node._boxes) {
      for (const b of node._boxes) {
        b.xMin += dx;
        b.xMax += dx;
      }
    }
    if (node.children && node.children.length > 0 && !node._collapsed) {
      node.children.forEach(c => shiftSubtree(c, dx));
    }
  }

  function layoutNode(node, depth = 0, y = 0) {
    node._depth = depth;
    node._y = y;
    node._width = nodeWidth;
    if (node._collapsed === undefined) {
      if (node.collapsed !== undefined) {
        node._collapsed = node.collapsed;
      } else {
        const isContainerRoot = (depth === 0 && (!node.trick || node.trick === '') && node.children && node.children.length > 1);
        node._collapsed = isContainerRoot ? false : true;
      }
    }
    if (!node.children || node.children.length === 0 || node._collapsed) {
      node._x = 0;
      node._boxes = [{
        yMin: y,
        yMax: y + nodeHeight,
        xMin: 0,
        xMax: nodeWidth
      }];
      return;
    }

    const gap = (node.children.length === 1) ? 34 : 66;
    const nextY = y + nodeHeight + gap;
    node.children.forEach(child => layoutNode(child, depth + 1, nextY));

    const combinedBoxes = [...node.children[0]._boxes];
    for (let i = 1; i < node.children.length; i++) {
      const prevChild = node.children[i - 1];
      const currChild = node.children[i];

      let minShift = (prevChild._x + nodeWidth + siblingGap) - currChild._x;

      const wPrev = getEdgeLabelWidth(prevChild);
      const wCurr = getEdgeLabelWidth(currChild);
      if (wPrev > 0 && wCurr > 0) {
        const labelShift = (prevChild._x + wPrev + wCurr + 16) - currChild._x;
        if (labelShift > minShift) {
          minShift = labelShift;
        }
      }

      for (const bCurr of currChild._boxes) {
        for (const bPrev of combinedBoxes) {
          if (bCurr.yMin < bPrev.yMax + verticalPad &&
              bCurr.yMax + verticalPad > bPrev.yMin) {
            const reqShift = (bPrev.xMax + siblingGap) - bCurr.xMin;
            if (reqShift > minShift) {
              minShift = reqShift;
            }
          }
        }
      }

      shiftSubtree(currChild, minShift);
      combinedBoxes.push(...currChild._boxes);
    }

    const firstChild = node.children[0];
    const lastChild = node.children[node.children.length - 1];
    node._x = (firstChild._x + lastChild._x) / 2;

    const startX = node._x + nodeWidth / 2;
    const startY = y + nodeHeight;
    const midY = (startY + nextY) / 2;
    for (const child of node.children) {
      const lw = getEdgeLabelWidth(child);
      if (lw > 0) {
        const endX = child._x + nodeWidth / 2;
        const midX = (startX + endX) / 2;
        combinedBoxes.push({
          yMin: midY - 12,
          yMax: midY + 12,
          xMin: midX - lw / 2,
          xMax: midX + lw / 2
        });
      }
    }

    combinedBoxes.push({
      yMin: y,
      yMax: y + nodeHeight,
      xMin: node._x,
      xMax: node._x + nodeWidth
    });
    node._boxes = combinedBoxes;
  }

  layoutNode(rootNode);
  if (rootNode._boxes && rootNode._boxes.length > 0) {
    let minX = Infinity;
    for (const b of rootNode._boxes) {
      if (b.xMin < minX) minX = b.xMin;
    }
    if (Number.isFinite(minX) && minX !== 0) {
      shiftSubtree(rootNode, -minX);
    }
  }

  // Pass 1: Draw Bezier SVG Links & HTML Edge Condition Pills
  function drawLinks(node) {
    if (node.children && node.children.length > 0 && !node._collapsed) {
      node.children.forEach(child => {
        const isTracedEdge = Boolean(
          activeTracedNodeSet &&
          activeTracedNodeSet.has(node) &&
          activeTracedNodeSet.has(child)
        );
        const handleEdgeClick = (e) => {
          if (hasMouseDragged) {
            e.stopPropagation();
            return;
          }
          e.stopPropagation();
          closeAllNodePopovers();
          expandAndInspectNode(child, rootNode, e);
        };

        const path = document.createElementNS('http://www.w3.org/2000/svg', 'path');
        const startX = node._x + nodeWidth / 2;
        const startY = node._y + nodeHeight;
        const endX = child._x + nodeWidth / 2;
        const endY = child._y;
        const midY = (startY + endY) / 2;

        const d = `M ${startX} ${startY} C ${startX} ${midY}, ${endX} ${midY}, ${endX} ${endY}`;
        path.setAttribute('d', d);
        let linkClass = child.failure ? 'tree-link tree-link-failure' : 'tree-link';
        if (isTracedEdge) {
          linkClass += ' traced-branch-link';
        }
        path.setAttribute('class', linkClass);
        path.setAttribute(
          'marker-end',
          isTracedEdge ? 'url(#arrow-traced)' : (child.failure ? 'url(#arrow-failure)' : 'url(#arrow)')
        );
        path.style.cursor = 'pointer';
        path.addEventListener('click', handleEdgeClick);
        if (treeRootGroup) {
          treeRootGroup.appendChild(path);
        }

        const hitTarget = document.createElementNS('http://www.w3.org/2000/svg', 'path');
        hitTarget.setAttribute('d', d);
        hitTarget.setAttribute('fill', 'none');
        hitTarget.setAttribute('stroke', 'transparent');
        hitTarget.setAttribute('stroke-width', '16');
        hitTarget.setAttribute('pointer-events', 'stroke');
        hitTarget.setAttribute('class', 'tree-link-hit-target');
        hitTarget.style.cursor = 'pointer';
        hitTarget.addEventListener('click', handleEdgeClick);
        hitTarget.addEventListener('mouseenter', () => path.classList.add('tree-link-hovered'));
        hitTarget.addEventListener('mouseleave', () => path.classList.remove('tree-link-hovered'));
        if (treeRootGroup) {
          treeRootGroup.appendChild(hitTarget);
        }

        if (child.condition && treeHtmlOverlay) {
          const midX = (startX + endX) / 2;
          let condText = child.condition;
          if (condText.startsWith('after ')) {
            condText = condText.substring(6);
          }
          if (typeof formatCardTokensForFrontend === 'function') {
            condText = formatCardTokensForFrontend(condText);
          }

          const pillBtn = document.createElement('button');
          pillBtn.type = 'button';
          let pillClass = 'tree-edge-pill';
          if (child.failure) pillClass += ' tree-edge-pill-failure';
          if (isTracedEdge) pillClass += ' tree-edge-pill-traced';
          pillBtn.className = pillClass;
          pillBtn.style.left = `${midX}px`;
          pillBtn.style.top = `${midY}px`;
          pillBtn.textContent = condText;
          pillBtn.title = `Inspect branch: ${condText}`;
          pillBtn.setAttribute('aria-label', `Inspect branch condition: ${condText}`);
          pillBtn.addEventListener('click', handleEdgeClick);
          pillBtn.addEventListener('mouseenter', () => path.classList.add('tree-link-hovered'));
          pillBtn.addEventListener('mouseleave', () => path.classList.remove('tree-link-hovered'));
          treeHtmlOverlay.appendChild(pillBtn);
        }

        drawLinks(child);
      });
    }
  }

  // Pass 2: Render HTML Node Cards in #treeHtmlOverlay
  function drawNodes(node) {
    if (!treeHtmlOverlay) return;

    const hasChildren = Boolean(node.children && node.children.length > 0);
    const cardEl = document.createElement('div');
    let cardClass = 'tree-node-card node-card node-action';
    if (node.type === 'condition') cardClass = 'tree-node-card node-card node-condition';
    if (node.type === 'outcome') {
      cardClass = node.failure
        ? 'tree-node-card node-card node-outcome-failure'
        : 'tree-node-card node-card node-outcome';
    }
    if (activeTracedNodeSet && activeTracedNodeSet.has(node)) {
      cardClass += ' traced-branch-node';
    }
    if (node === currentCenteredNode) {
      cardClass += ' centered-node';
    }
    if (hasChildren) {
      cardClass += ' has-toggle-btn';
    }
    if (node._depth === 0) {
      cardClass += ' popover-below';
    }
    cardEl.className = cardClass;
    cardEl.style.left = `${node._x}px`;
    cardEl.style.top = `${node._y}px`;
    cardEl.style.width = `${nodeWidth}px`;
    cardEl.style.height = `${nodeHeight}px`;

    // Proportional deal/failure fill layer
    const { dealFrac, failFrac } = getNodeFillProportions(node);
    const fillLayer = document.createElement('div');
    fillLayer.className = 'node-card-fill-layer';
    fillLayer.setAttribute('aria-hidden', 'true');
    if (dealFrac > 0) {
      const activeFill = document.createElement('div');
      activeFill.className = 'node-card-fill-active';
      activeFill.style.height = `${(dealFrac * 100).toFixed(2)}%`;

      const winPct = Math.max(0, (1 - failFrac) * 100);
      const failPct = Math.max(0, failFrac * 100);
      if (winPct > 0) {
        const winEl = document.createElement('div');
        winEl.className = 'node-card-fill-win';
        winEl.style.width = `${winPct.toFixed(2)}%`;
        activeFill.appendChild(winEl);
      }
      if (failPct > 0) {
        const failEl = document.createElement('div');
        failEl.className = 'node-card-fill-fail';
        failEl.style.width = `${failPct.toFixed(2)}%`;
        activeFill.appendChild(failEl);
      }
      fillLayer.appendChild(activeFill);
    }
    cardEl.appendChild(fillLayer);

    // Format title and details
    let rawTitle = node.label || node.trick || 'Node';
    if (rawTitle.startsWith('after ')) {
      rawTitle = rawTitle.substring(6);
    }
    if (typeof formatCardTokensForFrontend === 'function') {
      rawTitle = formatCardTokensForFrontend(rawTitle);
    }
    const { primary: detailText, secondary: failLineText } = formatNodeCardDealLines(node);

    // Primary inspection button
    const cardBtn = document.createElement('button');
    cardBtn.type = 'button';
    cardBtn.className = 'node-card-btn';

    const titleEl = document.createElement('span');
    titleEl.className = 'node-card-title';
    titleEl.textContent = rawTitle;
    cardBtn.appendChild(titleEl);

    if (detailText) {
      const detailEl = document.createElement('span');
      detailEl.className = 'node-card-detail';
      detailEl.textContent = detailText;
      cardBtn.appendChild(detailEl);
    }

    if (node.type === 'outcome' && node.ns_tricks !== undefined) {
      const highlightEl = document.createElement('span');
      highlightEl.className = 'node-card-highlight';
      highlightEl.textContent = `N/S Won: ${node.ns_tricks}`;
      cardBtn.appendChild(highlightEl);
    } else if (failLineText) {
      const failDetailEl = document.createElement('span');
      failDetailEl.className = 'node-card-detail';
      failDetailEl.textContent = failLineText;
      cardBtn.appendChild(failDetailEl);
    }

    // Accessible overflow popover for longer labels (hover, focus, and tap)
    const needsPopover = rawTitle.length > 22;
    if (needsPopover) {
      const popoverId = `tree-node-popover-${popoverCounter++}`;
      const popoverEl = document.createElement('div');
      popoverEl.id = popoverId;
      popoverEl.className = 'node-label-popover';
      popoverEl.setAttribute('role', 'tooltip');
      popoverEl.textContent = rawTitle;
      cardBtn.setAttribute('aria-describedby', popoverId);
      cardEl.appendChild(popoverEl);
    }

    cardBtn.addEventListener('click', (e) => {
      if (hasMouseDragged) {
        e.stopPropagation();
        return;
      }
      e.stopPropagation();
      if (needsPopover) {
        const willOpen = !cardEl.classList.contains('popover-open');
        closeAllNodePopovers(cardEl);
        cardEl.classList.toggle('popover-open', willOpen);
      } else {
        closeAllNodePopovers();
      }
      expandAndInspectNode(node, rootNode, e);
    });

    cardEl.appendChild(cardBtn);

    // 28px Expand / Collapse toggle button for non-leaf nodes
    let toggleBtn = null;
    if (hasChildren) {
      toggleBtn = document.createElement('button');
      toggleBtn.type = 'button';
      toggleBtn.className = 'node-toggle-btn';
      toggleBtn.setAttribute('aria-expanded', String(!node._collapsed));
      toggleBtn.setAttribute(
        'aria-label',
        `${node._collapsed ? 'Expand' : 'Collapse'} branch: ${rawTitle}`
      );
      toggleBtn.title = node._collapsed ? 'Expand branch' : 'Collapse branch';
      toggleBtn.textContent = node._collapsed ? '+' : '−';

      toggleBtn.addEventListener('mousedown', (e) => e.stopPropagation());
      toggleBtn.addEventListener('touchstart', (e) => e.stopPropagation(), { passive: true });
      toggleBtn.addEventListener('click', (e) => {
        if (hasMouseDragged) {
          e.stopPropagation();
          return;
        }
        e.stopPropagation();
        closeAllNodePopovers();
        node._collapsed = !node._collapsed;
        renderDecisionTree(rootNode, false);
        if (node._toggleBtn && typeof node._toggleBtn.focus === 'function') {
          node._toggleBtn.focus();
        }
      });

      cardEl.appendChild(toggleBtn);
    }

    node._cardEl = cardEl;
    node._cardBtn = cardBtn;
    node._toggleBtn = toggleBtn;

    treeHtmlOverlay.appendChild(cardEl);

    if (hasChildren && !node._collapsed) {
      node.children.forEach(child => drawNodes(child));
    }
  }

  drawLinks(rootNode);
  drawNodes(rootNode);

  if (resetView) {
    fitTreeTopAnchored(rootNode);
  }
}

function truncateText(str, maxLen) {
  if (!str) return '';
  return str.length > maxLen ? str.substring(0, maxLen - 3) + '...' : str;
}

function formatNodeCardDealLines(node) {
  const total = (node.total_boards !== undefined && node.total_boards > 0) ? node.total_boards : 0;
  const withPct = (n, denom = total) => denom > 0 ? `${n} (${((n / denom) * 100).toFixed(1)}%)` : `${n}`;
  if (node.failure) {
    const fails = node.failure_boards !== undefined ? node.failure_boards : (node.covered_boards || 0);
    if (fails === 0 && Array.isArray(node.boards) && node.boards.includes(-1)) {
      return { primary: 'Fails: Actual (#0)', secondary: '' };
    }
    return { primary: `Fails: ${withPct(fails)}`, secondary: '' };
  }
  const wins = node.success_boards !== undefined ? node.success_boards : node.covered_boards;
  if (wins === undefined) return { primary: '', secondary: '' };
  const fails = node.failure_boards || 0;
  if (fails > 0 && node.type !== 'outcome') {
    const branchTotal = wins + fails;
    return {
      primary: `Makes: ${withPct(wins, branchTotal)}`,
      secondary: `Fails: ${withPct(fails, branchTotal)}`
    };
  }
  return { primary: `Deals: ${withPct(wins)}`, secondary: '' };
}

// Deal counts for a node card / inspector. A failure leaf reports the deals
// that fail there; any other node reports the deals it makes and, when some
// of the deals reaching it go on to fail, that count as well.
function formatNodeDeals(node) {
  const { primary, secondary } = formatNodeCardDealLines(node);
  return secondary ? `${primary} · ${secondary}` : primary;
}

function formatInspectorConditionText(rawCondition) {
  if (!rawCondition || typeof rawCondition !== 'string') return '';
  let cText = rawCondition.trim();
  if (cText.startsWith('after ')) {
    cText = cText.substring(6).trim();
  }
  if (typeof formatCardTokensForFrontend === 'function') {
    cText = formatCardTokensForFrontend(cText);
  }
  return cText;
}

function buildInspectorPathModel(targetNode, options = {}) {
  const allowTracedBoard = Boolean(options && options.allowTracedBoard);

  // Traverse parent pointers to assemble root-to-node path
  const path = [];
  let curr = targetNode;
  while (curr) {
    path.unshift(curr);
    curr = curr._parent;
  }

  const isTracingBoard = Boolean(
    allowTracedBoard &&
    activeTracedBoardId !== null &&
    (!targetNode ||
     !Array.isArray(targetNode.boards) ||
     targetNode.boards.length === 0 ||
     targetNode.boards.includes(activeTracedBoardId))
  );
  const tracedBoardKey = isTracingBoard ? String(activeTracedBoardId) : null;

  // Determine initial leader
  let initialLeader = getSeatIndex(
    (leaderSelect && leaderSelect.value) ? leaderSelect.value : 'NORTH'
  );
  if (currentSolveData && currentSolveData.leader) {
    initialLeader = getSeatIndex(currentSolveData.leader);
  }
  const trumpCode = getTrumpCode();

  const initCur = (
    !isTracingBoard && typeof getActiveInitialCurTrick === 'function'
  )
    ? getActiveInitialCurTrick()
    : [];

  const seatPat = '([0-3]|north|east|south|west|n|e|s|w)';
  const winRegex = new RegExp(
    `(?:when|if)\\s+${seatPat}\\s+wins` +
    `(?:\\s+(?:the\\s+)?([A-Z0-9_,\\(\\)\\s]+))?`,
    'i'
  );
  const playRegex = new RegExp(
    `(?:when|if)\\s+${seatPat}\\s+plays\\s+([A-Z0-9_<]+)`,
    'i'
  );
  const discardRegex = new RegExp(
    `(?:when|if)\\s+${seatPat}\\s+discards`,
    'i'
  );

  let currentLeader = initialLeader;
  const trickRows = [];
  const pathConditions = [];
  let pendingConditions = [];

  path.forEach((pathNode, stepIdx) => {
    if (pathNode && pathNode.condition) {
      const cText = formatInspectorConditionText(pathNode.condition);
      if (cText) {
        pathConditions.push({
          trickNum: trickRows.length + 1,
          condition: cText,
          node: pathNode
        });
        pendingConditions.push({
          text: cText,
          parent: pathNode._parent || null,
          failure: Boolean(pathNode.failure)
        });
      }
    }

    let rawTrick = extractTrickString(pathNode);
    if (!rawTrick) return;

    let usedConcreteBoardTrick = false;
    if (tracedBoardKey !== null &&
        pathNode.board_to_trick &&
        pathNode.board_to_trick[tracedBoardKey]) {
      rawTrick = pathNode.board_to_trick[tracedBoardKey];
      usedConcreteBoardTrick = true;
    }

    const tokens = tokenizeTrick(rawTrick);
    if (tokens.length === 0) return;
    console.assert(tokens.length === 4, 'Expected 4 cards in trick:', rawTrick);

    if (typeof pathNode.leader === 'number' &&
        pathNode.leader >= 0 &&
        pathNode.leader <= 3) {
      currentLeader = pathNode.leader;
    }

    // Parse cards (substituting validated forced opening leads on Trick 1 when not tracing)
    const parsedCards = [];
    let leadSuit = null;

    tokens.forEach((tok, i) => {
      const cleanTok = tok.replace(/[\(\)]/g, '').trim();
      const isHonorWild = cleanTok.length >= 2 &&
        (cleanTok.slice(1) === 'X' || cleanTok.slice(1) === 'H');
      const isWildTok = !cleanTok ||
        cleanTok.includes('_') ||
        cleanTok.includes('x') ||
        cleanTok.includes('<') ||
        isHonorWild;
      const effectiveTok = (
        !usedConcreteBoardTrick &&
        trickRows.length === 0 &&
        i < initCur.length &&
        isWildTok
      )
        ? initCur[i]
        : tok;
      const cardObj = parseSingleCardToken(effectiveTok, leadSuit, trumpCode);
      if (i === 0) {
        leadSuit = cardObj.suit;
      }
      cardObj.seatIdx = (currentLeader + i) % 4;
      cardObj.seatName = getSeatName(cardObj.seatIdx);
      parsedCards.push(cardObj);
    });

    // Check explicit winner and branch card from next node or pathNode
    let explicitWinnerSeat = null;
    let explicitWinnerCard = null;
    let explicitPlayedSeat = null;
    let explicitPlayedCard = null;

    if (!usedConcreteBoardTrick) {
      // 1. Next node in path specifies the selected branch rule (branch_winner / condition)
      if (stepIdx + 1 < path.length) {
        const nextNode = path[stepIdx + 1];
        if (nextNode) {
          if (typeof nextNode.branch_winner === 'number' &&
              nextNode.branch_winner >= 0 &&
              nextNode.branch_winner <= 3) {
            explicitWinnerSeat = nextNode.branch_winner;
          }
          if (nextNode.condition) {
            const cond = nextNode.condition;
            const mWin = cond.match(winRegex);
            if (mWin) {
              if (explicitWinnerSeat === null) {
                explicitWinnerSeat = getSeatIndex(mWin[1]);
              }
              if (mWin[2]) {
                const cardList = mWin[2].trim().split(/[\s,]+/).filter(Boolean);
                if (cardList.length === 1) {
                  explicitWinnerCard = cardList[0].trim();
                }
              }
            }
            const mPlay = cond.match(playRegex);
            if (mPlay) {
              explicitPlayedSeat = getSeatIndex(mPlay[1]);
              explicitPlayedCard = mPlay[2].trim();
            } else {
              const mDiscard = cond.match(discardRegex);
              if (mDiscard) {
                explicitPlayedSeat = getSeatIndex(mDiscard[1]);
                explicitPlayedCard = 'R_';
              }
            }
          }
        }
      }

      // 2. Use pathNode.winner (populated directly from C++ WinnerPlayCondition / BoardState)
      if (explicitWinnerSeat === null &&
          typeof pathNode.winner === 'number' &&
          pathNode.winner >= 0 &&
          pathNode.winner <= 3) {
        explicitWinnerSeat = pathNode.winner;
      }

      // 3. Fall back to pathNode.label if needed
      if (explicitWinnerSeat === null && pathNode.label) {
        const mWin = pathNode.label.match(/\((North|East|South|West|N|E|S|W)\s+wins/i);
        if (mWin) {
          explicitWinnerSeat = getSeatIndex(mWin[1]);
        }
      }

      if (explicitPlayedSeat !== null && explicitPlayedCard) {
        const playedIdx = parsedCards.findIndex(c => c.seatIdx === explicitPlayedSeat);
        if (playedIdx !== -1) {
          const updatedCard = parseSingleCardToken(explicitPlayedCard, leadSuit, trumpCode);
          updatedCard.seatIdx = explicitPlayedSeat;
          updatedCard.seatName = getSeatName(explicitPlayedSeat);
          parsedCards[playedIdx] = updatedCard;
        }
      }
    }

    // Determine winning card index and update card token if specific winner card is provided
    let winningCardIdx = -1;

    if (!usedConcreteBoardTrick && explicitWinnerSeat !== null) {
      const foundIdx = parsedCards.findIndex(c => c.seatIdx === explicitWinnerSeat);
      if (foundIdx !== -1) {
        winningCardIdx = foundIdx;
        if (explicitWinnerCard) {
          const existingRaw = (parsedCards[foundIdx].raw || '').replace(/[\(\)]/g, '');
          const isHonorWild = existingRaw.length >= 2 &&
            (existingRaw.slice(1) === 'X' || existingRaw.slice(1) === 'H');
          const isWildcardSlot = !existingRaw ||
            existingRaw.includes('_') ||
            existingRaw.includes('x') ||
            existingRaw.includes('<') ||
            isHonorWild;
          if (isWildcardSlot || existingRaw.toUpperCase() === explicitWinnerCard.toUpperCase()) {
            // Update the played card for this seat if specified in the branch condition
            const updatedCard = parseSingleCardToken(explicitWinnerCard, leadSuit, trumpCode);
            updatedCard.seatIdx = explicitWinnerSeat;
            updatedCard.seatName = getSeatName(explicitWinnerSeat);
            parsedCards[foundIdx] = updatedCard;
          }
        }
      }
    }

    if (!usedConcreteBoardTrick && winningCardIdx === -1 && explicitWinnerCard !== null) {
      const foundIdx = parsedCards.findIndex(
        c => c.raw.toUpperCase().includes(explicitWinnerCard.toUpperCase())
      );
      if (foundIdx !== -1) {
        winningCardIdx = foundIdx;
      }
    }

    if (winningCardIdx === -1) {
      // Trump suit evaluation rules
      let bestIdx = 0;
      let bestIsTrump = (trumpCode !== 'NT' && parsedCards[0].suit === trumpCode);
      let bestVal = parsedCards[0].rankVal;

      for (let i = 1; i < parsedCards.length; i++) {
        const c = parsedCards[i];
        const isTrump = (trumpCode !== 'NT' && c.suit === trumpCode);

        if (isTrump && !bestIsTrump) {
          bestIdx = i;
          bestIsTrump = true;
          bestVal = c.rankVal;
        } else if (isTrump && bestIsTrump) {
          if (c.rankVal > bestVal) {
            bestIdx = i;
            bestVal = c.rankVal;
          }
        } else if (!isTrump && !bestIsTrump) {
          if (c.suit === leadSuit && c.rankVal > bestVal) {
            bestIdx = i;
            bestVal = c.rankVal;
          }
        }
      }
      winningCardIdx = bestIdx;
    }

    const winnerCard = parsedCards[winningCardIdx];
    const leadSeatName = getSeatName(currentLeader);
    const leadSeatBadge = `(${leadSeatName})`;
    const rowConditions = pendingConditions.slice();
    const condBeforeTrick = rowConditions.map(c => c.text).join(' → ');
    pendingConditions = [];

    trickRows.push({
      trickNum: trickRows.length + 1,
      leadSeatIdx: currentLeader,
      leadSeatBadge: leadSeatBadge,
      leadSeatName: leadSeatName,
      cards: parsedCards,
      winningCardIdx: winningCardIdx,
      winnerSeat: winnerCard ? winnerCard.seatName : '',
      condition: condBeforeTrick,
      conditions: rowConditions,
      node: pathNode
    });

    // Next trick leader is the winner of this trick
    if (winnerCard) {
      currentLeader = winnerCard.seatIdx;
    }
  });

  const trailingConditions = pendingConditions.slice();
  return {
    path,
    trickRows,
    pathConditions,
    trailingConditions,
    isTracingBoard,
    tracedBoardKey
  };
}

function createConditionBannerEl(condItem) {
  const condStr = typeof condItem === 'string'
    ? condItem
    : (condItem && condItem.text ? condItem.text : '');
  const isFailure = Boolean(
    condItem && typeof condItem === 'object' && condItem.failure
  );
  const bannerEl = document.createElement('div');
  bannerEl.className = isFailure
    ? 'trick-condition-banner trick-condition-banner-failure'
    : 'trick-condition-banner';
  bannerEl.title = `Branch condition: ${condStr}`;

  const arrowEl = document.createElement('span');
  arrowEl.className = 'trick-condition-arrow';
  arrowEl.setAttribute('aria-hidden', 'true');
  arrowEl.textContent = '↳';

  const textEl = document.createElement('span');
  textEl.className = 'trick-condition-text';
  textEl.textContent = condStr;

  bannerEl.appendChild(arrowEl);
  bannerEl.appendChild(textEl);
  return bannerEl;
}

function showNodeInspector(node, clickedNode = null, options = {}) {
  const autoSelectTrick = options.autoSelectTrick !== undefined ? Boolean(options.autoSelectTrick) : true;
  const openInspector = options.openInspector !== undefined ? Boolean(options.openInspector) : true;
  if (openInspector) {
    if (typeof setInspectorCollapsed === 'function') {
      setInspectorCollapsed(false);
    } else if (treeInspectorPanel) {
      treeInspectorPanel.classList.remove('collapsed');
    }
  }
  if (!inspectorContent) return;

  const trumpCode = getTrumpCode();
  const {
    path,
    trickRows,
    pathConditions,
    trailingConditions,
    isTracingBoard,
    tracedBoardKey
  } = buildInspectorPathModel(node, { allowTracedBoard: true });

  const trickSummaries = trickRows.map(tr => {
    const cardsStr = tr.cards
      .map(c => `${c.seatName}:${c.suit || ''}${c.rankStr || ''}`)
      .join(' ');
    const condPrefix = tr.condition ? `[${tr.condition}] ` : '';
    return `${condPrefix}#${tr.trickNum} (${tr.leadSeatName}): ${cardsStr} -> ${tr.winnerSeat} wins`;
  });
  trailingConditions.forEach(tc => {
    if (tc && tc.text) {
      trickSummaries.push(`[${tc.text}]`);
    }
  });

  currentInspectedState = {
    leafLabel: node ? (node.label || '') : '',
    selectedTrickNum: null,
    trickSummaries,
    pathConditions: pathConditions.map(pc => ({
      trick_num: pc.trickNum,
      condition: pc.condition
    })),
    trailingConditions: trailingConditions.map(tc => tc.text)
  };

  // Render Inspector Panel HTML
  inspectorContent.innerHTML = '';

  // Traced Hand Banner (when tracing a specific board)
  if (isTracingBoard) {
    const handNum = activeTracedBoardId + 1;
    const isActualHand = (activeTracedBoardId === -1);
    const isFail = Boolean(
      (activeTracedDeal && activeTracedDeal.succeeded === false) ||
      (node && node.failure)
    );
    const bannerEl = document.createElement('div');
    bannerEl.className = `traced-hand-banner${isFail ? ' traced-hand-failure' : ''}`;
    let holdingsHtml = '';
    if (activeTracedDeal) {
      const formatCompactHand = (hStr) => {
        const suits = parseHandToSuits(hStr || '');
        return [
          `<span class="card-suit-s">♠</span>${suits.S || '-'}`,
          `<span class="card-suit-h">♥</span>${suits.H || '-'}`,
          `<span class="card-suit-d">♦</span>${suits.D || '-'}`,
          `<span class="card-suit-c">♣</span>${suits.C || '-'}`
        ].join(' ');
      };
      const rotMap = (typeof getRotationSeatMap === 'function')
        ? getRotationSeatMap()
        : { declSeat: 'N', lhoSeat: 'E', dummySeat: 'S', rhoSeat: 'W' };
      const tableDeal = (typeof getTableCompassDealHands === 'function')
        ? getTableCompassDealHands(activeTracedDeal)
        : activeTracedDeal;
      const defSeats = (rotMap.declSeat === 'E' || rotMap.declSeat === 'W')
        ? [rotMap.lhoSeat, rotMap.rhoSeat]
        : ['W', 'E'];
      holdingsHtml = `
        <div class="traced-hand-holdings">
          <div><strong>${defSeats[0]}:</strong> ${formatCompactHand(tableDeal[defSeats[0]])}</div>
          <div><strong>${defSeats[1]}:</strong> ${formatCompactHand(tableDeal[defSeats[1]])}</div>
        </div>
      `;
    }
    const handTitleText = isActualHand
      ? 'Traced Hand #0 (Actual Layout)'
      : `Traced Hand #${handNum}`;
    bannerEl.innerHTML = `
      <div class="traced-hand-banner-header">
        <span class="traced-hand-title">${handTitleText}</span>
        <span class="traced-hand-badge ${isFail ? 'badge-fails' : 'badge-makes'}">${isFail ? 'FAILS' : 'MAKES'}</span>
      </div>
      ${holdingsHtml}
    `;
    inspectorContent.appendChild(bannerEl);
  }

  // Helper to update Deal SVG card states for a selected trick index
  function selectTrickInInspector(selectedIdx, rowElements, updateTreeHighlight = true) {
    if (selectedIdx === null || selectedIdx < 0 || selectedIdx >= trickRows.length) {
      if (currentInspectedState) currentInspectedState.selectedTrickNum = null;
      activeTrickCardStates = null;
      activeProposalContext = null;
      updateProposeLineBarUI();
      if (updateTreeHighlight) {
        currentCenteredNode = null;
        updateCenteredNodeHighlight();
      }
      if (rowElements) {
        rowElements.forEach(el => {
          el.classList.remove('trick-row-selected', 'trick-row-past');
          el.setAttribute('aria-pressed', 'false');
        });
      }
      updateDealSvg();
      return;
    }

    if (currentInspectedState) {
      currentInspectedState.selectedTrickNum = trickRows[selectedIdx].trickNum;
    }
    if (updateTreeHighlight && trickRows[selectedIdx].node) {
      currentCenteredNode = trickRows[selectedIdx].node;
      updateCenteredNodeHighlight();
    }

    const states = {
      N: { played: [], current: [] },
      E: { played: [], current: [] },
      S: { played: [], current: [] },
      W: { played: [], current: [] },
      U: { played: [], current: [] }
    };

    const hasTracedEW = Boolean(isTracingBoard && activeTracedDeal && (activeTracedDeal.E || activeTracedDeal.W));
    const eKnownSuits = parseHandToSuits(hasTracedEW ? (activeTracedDeal.E || '') : (inputEast ? inputEast.value : ''));
    const wKnownSuits = parseHandToSuits(hasTracedEW ? (activeTracedDeal.W || '') : (inputWest ? inputWest.value : ''));
    const eSuitTokens = {
      S: tokenizeSuitRanks(eKnownSuits.S || '-'),
      H: tokenizeSuitRanks(eKnownSuits.H || '-'),
      D: tokenizeSuitRanks(eKnownSuits.D || '-'),
      C: tokenizeSuitRanks(eKnownSuits.C || '-')
    };
    const eUsedMasks = {
      S: new Array(eSuitTokens.S.length).fill(false),
      H: new Array(eSuitTokens.H.length).fill(false),
      D: new Array(eSuitTokens.D.length).fill(false),
      C: new Array(eSuitTokens.C.length).fill(false)
    };
    const wSuitTokens = {
      S: tokenizeSuitRanks(wKnownSuits.S || '-'),
      H: tokenizeSuitRanks(wKnownSuits.H || '-'),
      D: tokenizeSuitRanks(wKnownSuits.D || '-'),
      C: tokenizeSuitRanks(wKnownSuits.C || '-')
    };
    const wUsedMasks = {
      S: new Array(wSuitTokens.S.length).fill(false),
      H: new Array(wSuitTokens.H.length).fill(false),
      D: new Array(wSuitTokens.D.length).fill(false),
      C: new Array(wSuitTokens.C.length).fill(false)
    };
    const uStr = inputUnknownCards ? inputUnknownCards.value.trim() : '';
    const uHasCards = !hasTracedEW && countUnknownCardsString(uStr) > 0;
    const uSuits = parseHandToSuits(uStr);
    const uSuitTokens = {
      S: tokenizeSuitRanks(uSuits.S || '-'),
      H: tokenizeSuitRanks(uSuits.H || '-'),
      D: tokenizeSuitRanks(uSuits.D || '-'),
      C: tokenizeSuitRanks(uSuits.C || '-')
    };
    const uUsedMasks = {
      S: new Array(uSuitTokens.S.length).fill(false),
      H: new Array(uSuitTokens.H.length).fill(false),
      D: new Array(uSuitTokens.D.length).fill(false),
      C: new Array(uSuitTokens.C.length).fill(false)
    };

    // Pick the traced board ID (if active) or a representative board covered by this inspected line
    let repBoardId = tracedBoardKey;
    if (repBoardId === null && node && Array.isArray(node.boards) && node.boards.length > 0) {
      repBoardId = String(node.boards[0]);
    } else if (repBoardId === null && trickRows[selectedIdx].node &&
               Array.isArray(trickRows[selectedIdx].node.boards) &&
               trickRows[selectedIdx].node.boards.length > 0) {
      repBoardId = String(trickRows[selectedIdx].node.boards[0]);
    }

    const resolveActualCardsForTrick = (tr) => {
      if (!tr || !tr.node) return tr.cards;
      let rawBoardTrick = null;
      if (repBoardId !== null && tr.node.board_to_trick && tr.node.board_to_trick[repBoardId]) {
        rawBoardTrick = tr.node.board_to_trick[repBoardId];
      } else if (tr.node.board_to_trick) {
        const keys = Object.keys(tr.node.board_to_trick);
        if (keys.length > 0) {
          rawBoardTrick = tr.node.board_to_trick[keys[0]];
        }
      } else if (tr.node.trick_full && tr.node.trick_full.includes('/')) {
        const slashParts = tr.node.trick_full.split('/');
        if (slashParts.length > 1) {
          rawBoardTrick = slashParts[1].trim();
        }
      }
      if (!rawBoardTrick) return tr.cards;
      const rawToks = tokenizeTrick(rawBoardTrick);
      if (rawToks.length !== tr.cards.length) return tr.cards;
      let leadSuit = null;
      return tr.cards.map((origCard, idx) => {
        const actualParsed = parseSingleCardToken(rawToks[idx], leadSuit, trumpCode);
        if (idx === 0) leadSuit = actualParsed.suit;
        // If the generalized card was unsuited ('__') or wildcard ('x'/'_'/'H'/'<H'), use the concrete card from the board
        if (!origCard.suit || origCard.rankStr === '__' || origCard.rankStr === '_' ||
            origCard.rankStr === 'x' || origCard.rankStr === 'X' || origCard.rankStr === 'H' ||
            (origCard.rankStr && origCard.rankStr.startsWith('<'))) {
          return Object.assign({}, origCard, {
            suit: actualParsed.suit,
            rankStr: actualParsed.rankStr,
            rankVal: actualParsed.rankVal,
            suitSym: actualParsed.suitSym,
            suitClass: actualParsed.suitClass,
            displayStr: actualParsed.displayStr
          });
        }
        return origCard;
      });
    };

    const recordCard = (cardObj, bucket, isLead = false) => {
      if (!cardObj) return;
      const seat = cardObj.seatName;
      const entry = Object.assign({}, cardObj, { isLead });
      if ((seat === 'E' || seat === 'W') && uHasCards) {
        const knownTokens = (seat === 'E') ? eSuitTokens : wSuitTokens;
        const knownMasks = (seat === 'E') ? eUsedMasks : wUsedMasks;
        let matchedKnown = false;
        if (entry.suit && knownTokens[entry.suit]) {
          const kIdx = matchCardIndexInTokens(entry.suit, knownTokens[entry.suit], knownMasks[entry.suit], entry);
          if (kIdx !== -1) {
            knownMasks[entry.suit][kIdx] = true;
            matchedKnown = true;
          }
        }
        if (!matchedKnown) {
          let sKey = entry.suit;
          // Fallback if suit is still null (e.g. '__' without board_to_trick): pick first suit in Unknown Cards with remaining cards
          if (!sKey) {
            for (const candidateSuit of ['S', 'H', 'D', 'C']) {
              const remIdx = uSuitTokens[candidateSuit].findIndex((_, idx) => !uUsedMasks[candidateSuit][idx]);
              if (remIdx !== -1) {
                sKey = candidateSuit;
                entry.suit = candidateSuit;
                break;
              }
            }
          }
          if (sKey && uSuitTokens[sKey]) {
            const uIdx = matchCardIndexInTokens(sKey, uSuitTokens[sKey], uUsedMasks[sKey], entry);
            if (uIdx !== -1) {
              uUsedMasks[sKey][uIdx] = true;
              const matchedTok = uSuitTokens[sKey][uIdx];
              const isPatWild = (entry.rankStr === 'x' || entry.rankStr === 'X' ||
                                 entry.rankStr === 'H' ||
                                 entry.rankStr === '_' || entry.rankStr === '__' ||
                                 (entry.rankStr && entry.rankStr.startsWith('<')));
              entry.movedToken = isPatWild ? matchedTok : entry.rankStr;
            }
          }
          states.U[bucket].push(entry);
        }
      }
      if (seat && states[seat] && entry.suit) {
        states[seat][bucket].push(entry);
      }
    };

    let nsTricksBefore = 0;
    const prefixTrickRows = [];
    for (let i = 0; i < selectedIdx; i++) {
      const tr = trickRows[i];
      const resolvedCards = resolveActualCardsForTrick(tr);
      resolvedCards.forEach(c => recordCard(c, 'played', false));
      if (tr.winnerSeat === 'N' || tr.winnerSeat === 'S') {
        nsTricksBefore++;
      }
      prefixTrickRows.push({
        trickNum: tr.trickNum,
        leadSeatIdx: tr.leadSeatIdx,
        leadSeatName: tr.leadSeatName,
        cards: resolvedCards.map(c => Object.assign({}, c)),
        winningCardIdx: tr.winningCardIdx,
        winnerSeat: tr.winnerSeat,
        winnerSeatIdx: (tr.cards[tr.winningCardIdx] ? tr.cards[tr.winningCardIdx].seatIdx : tr.leadSeatIdx),
        boardToTrick: (tr.node && tr.node.board_to_trick)
          ? Object.assign({}, tr.node.board_to_trick)
          : null
      });
    }

    const selectedTrickRow = trickRows[selectedIdx];
    const playedBeforeSelected = clonePlayStates(states);
    const currentResolvedCards = resolveActualCardsForTrick(selectedTrickRow);
    currentResolvedCards.forEach((c, idx) => recordCard(c, 'current', idx === 0));
    const selectedTrickStates = clonePlayStates(states);

    const collectSubtreeBoardIds = (rootNode) => {
      const set = new Set();
      const walk = (n) => {
        if (!n) return;
        if (Array.isArray(n.boards)) {
          n.boards.forEach(b => {
            if (typeof b === 'number' && b >= 0) set.add(b);
          });
        }
        if (Array.isArray(n.children)) {
          n.children.forEach(walk);
        }
      };
      walk(rootNode);
      return Array.from(set).sort((a, b) => a - b);
    };

    const trickNode = selectedTrickRow.node;
    let startOfTrickNode = trickNode;
    if (trickNode && trickNode._parent &&
        !extractTrickString(trickNode._parent) &&
        trickNode.condition &&
        trickNode.condition === trickNode.trick) {
      startOfTrickNode = trickNode._parent;
    }
    const branchBeforeTrickIds = collectSubtreeBoardIds(startOfTrickNode);

    let inTrickNode = trickNode;
    const trickPathIdx = path.indexOf(trickNode);
    if (trickPathIdx !== -1 && trickPathIdx + 1 < path.length) {
      const nextPathNode = path[trickPathIdx + 1];
      if (nextPathNode && nextPathNode.condition &&
          (/(?:when|if)\s+([0-3]|north|east|south|west|n|e|s|w)\s+(?:plays|discards)/i.test(nextPathNode.condition) ||
           /(?:when|if)\s+([0-3]|north|east|south|west|n|e|s|w)\s+wins/i.test(nextPathNode.condition))) {
        inTrickNode = nextPathNode;
      }
    }
    const branchInTrickIds = collectSubtreeBoardIds(inTrickNode);

    const initCur = (selectedIdx === 0 && selectedTrickRow.trickNum === 1)
      ? getActiveInitialCurTrick()
      : [];
    const initialProposedCards = [];
    if (initCur.length > 0) {
      let leadSuit = null;
      initCur.forEach((cStr, idx) => {
        const seatIdx = (selectedTrickRow.leadSeatIdx + idx) % 4;
        const seatName = getSeatName(seatIdx);
        const parsed = parseSingleCardToken(cStr, leadSuit, trumpCode);
        if (idx === 0) leadSuit = parsed.suit;
        parsed.seatIdx = seatIdx;
        parsed.seatName = seatName;
        parsed.fromUnknown = false;
        parsed.movedToken = parsed.rankStr;
        parsed.clickedToken = parsed.rankStr;
        initialProposedCards.push(parsed);
      });
    }
    activeProposalContext = {
      trickNum: selectedTrickRow.trickNum,
      selectedIdx: selectedIdx,
      leaderIdx: selectedTrickRow.leadSeatIdx,
      nsTricksBefore: nsTricksBefore,
      playedStates: playedBeforeSelected,
      selectedTrickStates: selectedTrickStates,
      prefixTrickRows: prefixTrickRows,
      branchBeforeTrickIds: branchBeforeTrickIds,
      branchInTrickIds: branchInTrickIds,
      branchTrickCards: currentResolvedCards.map(c => Object.assign({}, c)),
      initialCurCount: initialProposedCards.length,
      proposedCards: initialProposedCards.slice()
    };

    if (rowElements) {
      rowElements.forEach((el, idx) => {
        el.classList.toggle('trick-row-selected', idx === selectedIdx);
        el.classList.toggle('trick-row-past', idx < selectedIdx);
        el.setAttribute('aria-pressed', String(idx === selectedIdx));
      });
    }
    applyProposalStateToSvg();
  }

  // Reset card highlights when switching inspected node until a trick is clicked
  activeTrickCardStates = null;
  activeProposalContext = null;
  updateProposeLineBarUI();
  updateDealSvg();

  // Trick Section
  const trickSection = document.createElement('div');
  trickSection.innerHTML = `<div class="trick-section-header">Line of Play (${trickRows.length} Trick${trickRows.length !== 1 ? 's' : ''})</div>`;

  if (trickRows.length === 0) {
    const isUnselectedRoot = (
      pathConditions.length === 0 &&
      !(node && node.failure) &&
      path.length <= 1
    );
    if (isUnselectedRoot) {
      const emptyNote = document.createElement('div');
      emptyNote.className = 'inspector-placeholder';
      emptyNote.textContent = 'Root node selected. Click a decision node in the tree below to inspect played tricks.';
      trickSection.appendChild(emptyNote);
    } else {
      const listContainer = document.createElement('div');
      listContainer.className = 'trick-list';
      trailingConditions.forEach((condItem) => {
        listContainer.appendChild(createConditionBannerEl(condItem));
      });

      const summaryCard = document.createElement('div');
      summaryCard.className = (node && node.failure)
        ? 'node-summary-card node-summary-card-failure'
        : 'node-summary-card';

      const summaryTitle = document.createElement('div');
      summaryTitle.className = 'node-summary-title';
      const rawTitle = (node && (node.label || node.trick)) || 'Conditional Branch';
      summaryTitle.textContent = formatInspectorConditionText(rawTitle) || rawTitle;
      summaryCard.appendChild(summaryTitle);

      const dealsLine = node ? formatNodeDeals(node) : '';
      const statusNote = (
        node && Array.isArray(node.children) && node.children.length > 0
      )
        ? 'No completed tricks yet — select a child trick node to inspect card play.'
        : 'Branch ends before Trick 1 completes.';
      const summaryDetail = document.createElement('div');
      summaryDetail.className = 'node-summary-detail';
      summaryDetail.textContent = dealsLine
        ? `${dealsLine} · ${statusNote}`
        : statusNote;
      summaryCard.appendChild(summaryDetail);

      listContainer.appendChild(summaryCard);
      trickSection.appendChild(listContainer);
    }
  } else {
    const listContainer = document.createElement('div');
    listContainer.className = 'trick-list';
    const rowElements = [];
    let selectedTrickIdx = null;

    // Column headers: N, E, S, W
    const headerRow = document.createElement('div');
    headerRow.className = 'trick-columns-header';
    headerRow.innerHTML = `
      <div class="trick-row-meta"></div>
      <div class="card-chips-row">
        <span class="trick-seat-col-header seat-col-ns">N</span>
        <span class="trick-seat-col-header seat-col-ew">E</span>
        <span class="trick-seat-col-header seat-col-ns">S</span>
        <span class="trick-seat-col-header seat-col-ew">W</span>
      </div>
    `;
    listContainer.appendChild(headerRow);

    trickRows.forEach((tr, rowIdx) => {
      const rowConds = (Array.isArray(tr.conditions) && tr.conditions.length > 0)
        ? tr.conditions
        : (tr.condition ? [tr.condition] : []);
      rowConds.forEach((condItem) => {
        listContainer.appendChild(createConditionBannerEl(condItem));
      });

      const rowEl = document.createElement('div');
      rowEl.className = 'trick-row';
      rowEl.setAttribute('tabindex', '0');
      rowEl.setAttribute('role', 'button');
      rowEl.setAttribute('aria-pressed', 'false');
      rowEl.setAttribute(
        'aria-label',
        `Trick ${tr.trickNum}: ${tr.cards.map(c => `${c.seatName} ${c.displayStr}`).join(', ')}`
      );
      rowEl.title = `Click to highlight Trick ${tr.trickNum} cards on deal diagram`;
      rowElements.push(rowEl);

      const activateTrickRow = () => {
        if (selectedTrickIdx === rowIdx) {
          selectedTrickIdx = null;
          selectTrickInInspector(null, rowElements);
        } else {
          selectedTrickIdx = rowIdx;
          selectTrickInInspector(rowIdx, rowElements);
          if (tr.node) {
            centerNodeInTree(tr.node);
          }
        }
      };

      rowEl.addEventListener('click', activateTrickRow);
      rowEl.addEventListener('keydown', (e) => {
        if (e.key === 'Enter' || e.key === ' ') {
          e.preventDefault();
          activateTrickRow();
        } else if (e.key === 'ArrowDown' && rowIdx + 1 < rowElements.length) {
          e.preventDefault();
          rowElements[rowIdx + 1].focus();
        } else if (e.key === 'ArrowUp' && rowIdx > 0) {
          e.preventDefault();
          rowElements[rowIdx - 1].focus();
        }
      });

      const metaEl = document.createElement('div');
      metaEl.className = 'trick-row-meta';

      const labelEl = document.createElement('span');
      labelEl.className = 'trick-label clickable';
      labelEl.textContent = `#${tr.trickNum}`;
      labelEl.title = `Click to highlight Trick ${tr.trickNum} and center in decision tree`;

      labelEl.addEventListener('click', (e) => {
        e.stopPropagation();
        selectedTrickIdx = rowIdx;
        selectTrickInInspector(rowIdx, rowElements);
        if (tr.node) {
          centerNodeInTree(tr.node);
        }
      });

      metaEl.appendChild(labelEl);
      rowEl.appendChild(metaEl);

      const chipsRow = document.createElement('div');
      chipsRow.className = 'card-chips-row';

      const isWinnerEW = (tr.winnerSeat === 'E' || tr.winnerSeat === 'W');
      const winnerThemeClass = isWinnerEW ? 'card-winner-ew' : 'card-winner-ns';

      // Always display cards in fixed N (0), E (1), S (2), W (3) order
      [0, 1, 2, 3].forEach((seatIdx) => {
        const playIdx = tr.cards.findIndex(card => card.seatIdx === seatIdx);
        console.assert(playIdx !== -1, 'Expected all 4 seats in trick', tr);
        const c = tr.cards[playIdx];
        const chip = document.createElement('span');
        const isWinner = (playIdx === tr.winningCardIdx);
        const isLead = (seatIdx === tr.leadSeatIdx);
        const classes = ['card-chip', c.suitClass];
        if (isWinner) {
          classes.push('card-winner', winnerThemeClass);
        }
        if (isLead) {
          classes.push('card-lead');
        }
        chip.className = classes.join(' ');
        let wildcardHint = '';
        if (c.rankStr === 'H') {
          wildcardHint = ' — Honor (10–A)';
        } else if (c.rankStr === 'x') {
          wildcardHint = ' — Low spot card (2–9)';
        } else if (c.rankStr === '_') {
          wildcardHint = ' — Any card in suit';
        } else if (c.rankStr === 'R_') {
          wildcardHint = ' — Discard / show-out';
        } else if (c.rankStr && c.rankStr.startsWith('<')) {
          wildcardHint = ` — Lower than ${c.rankStr.slice(1)}`;
        }
        chip.title = `${isLead ? 'Led' : 'Played'} by ${c.seatName}${isWinner ? ' (Winner)' : ''}${wildcardHint}`;
        const safeRankHtml = String(c.rankStr || '').replace(/</g, '&lt;');
        const innerHtml = c.suitSym
          ? `<span class="suit-symbol">${c.suitSym}</span><span class="card-rank">${safeRankHtml}</span>`
          : `<span class="card-rank">${safeRankHtml}</span>`;
        chip.innerHTML = `<span class="card-chip-content">${innerHtml}</span>`;
        chipsRow.appendChild(chip);
      });

      rowEl.appendChild(chipsRow);
      listContainer.appendChild(rowEl);
    });

    trailingConditions.forEach((condItem) => {
      listContainer.appendChild(createConditionBannerEl(condItem));
    });

    trickSection.appendChild(listContainer);

    if (autoSelectTrick && clickedNode) {
      let clickedRowIdx = trickRows.findIndex(tr => tr.node === clickedNode);
      let isExactTrickNode = (clickedRowIdx !== -1);
      if (clickedRowIdx === -1) {
        let anc = clickedNode._parent;
        while (anc && clickedRowIdx === -1) {
          clickedRowIdx = trickRows.findIndex(tr => tr.node === anc);
          anc = anc._parent;
        }
      }
      if (clickedRowIdx !== -1) {
        selectedTrickIdx = clickedRowIdx;
        selectTrickInInspector(clickedRowIdx, rowElements, isExactTrickNode);
      }
    }
  }

  inspectorContent.appendChild(trickSection);
}

function getSeatIndex(seatStr) {
  if (!seatStr) return 0;
  const s = seatStr.trim().toUpperCase();
  if (s.startsWith('N') || s === '0') return 0; // NORTH
  if (s.startsWith('E') || s === '1' || s === '3') {
    if (s === '1') return 1; // EAST in C++ enum (NORTH=0, EAST=1, SOUTH=2, WEST=3)
    if (s === '3') return 3; // WEST
    if (s.startsWith('E')) return 1;
  }
  if (s.startsWith('S') || s === '2') return 2; // SOUTH
  if (s.startsWith('W')) return 3; // WEST
  return 0;
}

function getSeatName(seatIdx) {
  const seats = ['N', 'E', 'S', 'W'];
  return seats[((seatIdx % 4) + 4) % 4];
}

function getTrumpCode(strainOverride, fallback = 'S') {
  let val;
  if (strainOverride !== undefined) {
    val = strainOverride;
  } else {
    if (typeof trumpSelect === 'undefined' || !trumpSelect) return fallback;
    val = trumpSelect.value;
  }
  if (val === 'SPADES') return 'S';
  if (val === 'HEARTS') return 'H';
  if (val === 'DIAMONDS') return 'D';
  if (val === 'CLUBS') return 'C';
  if (val === 'NOTRUMP') return 'NT';
  return fallback;
}

function tokenizeTrick(trickStr) {
  if (!trickStr) return [];
  const cleaned = trickStr.replace(/,/g, ' ');
  const regex = /\([^\)]+\)|[S|H|D|C][<A|K|Q|J|T|10|9|8|7|6|5|4|3|2|H|X|x|_]+|[A|K|Q|J|T|10|9|8|7|6|5|4|3|2]+[S|H|D|C]|\S+/gi;
  const matches = cleaned.match(regex) || [];
  return matches.filter(m => m.trim().length > 0);
}

function parseSingleCardToken(token, leadSuit, trumpSuit) {
  let rawClean = token.replace(/[\(\)]/g, '').trim();
  let cleanToken = rawClean.toUpperCase();
  let suit = null;
  let rankStr = '';

  if (cleanToken === 'R_' || cleanToken === 'R' || (cleanToken.startsWith('R') && cleanToken.length <= 2)) {
    suit = null;
    rankStr = cleanToken;
  } else if (cleanToken === '__' || cleanToken === '_' || cleanToken.startsWith('_')) {
    suit = null;
    rankStr = cleanToken;
  } else {
    if (['S', 'H', 'D', 'C'].includes(cleanToken.charAt(0))) {
      suit = cleanToken.charAt(0);
      rankStr = rawClean.substring(1);
    } else if (['S', 'H', 'D', 'C'].includes(cleanToken.charAt(cleanToken.length - 1))) {
      suit = cleanToken.charAt(cleanToken.length - 1);
      rankStr = rawClean.substring(0, rawClean.length - 1);
    } else {
      suit = leadSuit || 'S';
      rankStr = rawClean;
    }
  }

  if (rankStr === '10') rankStr = 'T';
  if (rankStr === '') rankStr = '_';
  if (rankStr !== 'x') rankStr = rankStr.toUpperCase();
  if (rankStr === 'X') rankStr = 'H';

  const rankValueMap = {
    'A': 14, 'K': 13, 'Q': 12, 'J': 11, 'T': 10, '10': 10,
    'H': 10.5, 'X': 10.5,
    '9': 9, '8': 8, '7': 7, '6': 6, '5': 5, '4': 4, '3': 3, '2': 2
  };
  const rankVal = rankValueMap[rankStr] || 1;

  let suitSym = '';
  let suitClass = 'card-suit-neutral';
  if (suit === 'S') { suitSym = '♠'; suitClass = 'card-suit-s'; }
  else if (suit === 'H') { suitSym = '♥'; suitClass = 'card-suit-h'; }
  else if (suit === 'D') { suitSym = '♦'; suitClass = 'card-suit-d'; }
  else if (suit === 'C') { suitSym = '♣'; suitClass = 'card-suit-c'; }

  const displayStr = suitSym ? `${suitSym}${rankStr}` : rankStr;

  return {
    raw: token,
    suit: suit,
    rankStr: rankStr,
    rankVal: rankVal,
    suitSym: suitSym,
    suitClass: suitClass,
    displayStr: displayStr
  };
}

function extractTrickString(node) {
  if (!node) return null;

  // Check if node.label explicitly matches "Trick <N>:" or "#<N>:"
  if (node.label && /^(?:Trick\s+\d+|#\d+):/i.test(node.label.trim())) {
    let lbl = node.label.trim();
    const colonIdx = lbl.indexOf(':');
    if (colonIdx !== -1) {
      let cardsPart = lbl.substring(colonIdx + 1).trim();
      // Remove trailing parenthesized outcome/winner metadata
      cardsPart = cardsPart.replace(/\s*\([^)]*(?:wins|tricks|won|succeeded|failed)[^)]*\)\s*/gi, '').trim();
      if (cardsPart.length > 0) {
        return cardsPart;
      }
    }
  }

  // Fall back to node.trick if present and valid
  if (node.trick && typeof node.trick === 'string') {
    const trimmed = node.trick.trim();
    if (trimmed.length > 0 &&
        !/^solve/i.test(trimmed) &&
        !/^defender/i.test(trimmed) &&
        !/^declarer/i.test(trimmed) &&
        !/^optimal/i.test(trimmed) &&
        !/is led/i.test(trimmed) &&
        !/variants/i.test(trimmed) &&
        !/hand /i.test(trimmed)) {
      return trimmed;
    }
  }

  return null;
}

// Pan & Zoom Implementation
function updateTransform() {
  if (treeRootGroup) {
    treeRootGroup.setAttribute('transform', `translate(${panX}, ${panY}) scale(${zoomLevel})`);
  }
  if (treeHtmlOverlay) {
    treeHtmlOverlay.style.transform = `translate(${panX}px, ${panY}px) scale(${zoomLevel})`;
  }
}

function zoomAroundPoint(targetZoom, focalX, focalY) {
  const newZoom = Math.max(0.3, Math.min(3.0, targetZoom));
  const worldX = (focalX - panX) / zoomLevel;
  const worldY = (focalY - panY) / zoomLevel;
  zoomLevel = newZoom;
  panX = focalX - worldX * newZoom;
  panY = focalY - worldY * newZoom;
  treeCameraMode = 'manual';
  updateTransform();
}

if (typeof ResizeObserver === 'function' && treeViewport) {
  const treeViewportResizeObserver = new ResizeObserver((entries) => {
    const entry = entries && entries[0];
    const newW = entry && entry.contentRect
      ? entry.contentRect.width
      : (treeViewport.clientWidth || 0);
    const newH = entry && entry.contentRect
      ? entry.contentRect.height
      : (treeViewport.clientHeight || 0);
    if (newW <= 0 || newH <= 0) return;

    const prevW = lastObservedViewportWidth;
    const prevH = lastObservedViewportHeight;
    lastObservedViewportWidth = newW;
    lastObservedViewportHeight = newH;

    if (!currentTreeData) return;
    if (prevW === 0 || prevH === 0) {
      if (treeCameraMode === 'fit') {
        fitTreeTopAnchored(currentTreeData);
      }
      return;
    }
    if (Math.abs(newW - prevW) < 1 && Math.abs(newH - prevH) < 1) return;

    if (treeCameraMode === 'fit') {
      fitTreeTopAnchored(currentTreeData);
    } else if (treeCameraMode === 'node' && currentCenteredNode && currentCenteredNode._x !== undefined) {
      const nodeCenterX = currentCenteredNode._x + TREE_NODE_WIDTH / 2;
      panX = (newW / 2) - (nodeCenterX * zoomLevel);
      updateTransform();
    } else {
      panX += (newW - prevW) / 2;
      updateTransform();
    }
  });
  treeViewportResizeObserver.observe(treeViewport);
}

treeViewport.addEventListener('click', () => {
  if (!hasMouseDragged) {
    closeAllNodePopovers();
  }
});

window.addEventListener('keydown', (e) => {
  if (e.key === 'Escape') {
    closeAllNodePopovers();
  }
});

treeViewport.addEventListener('mousedown', (e) => {
  clearTimeout(mouseDragResetTimeout);
  isDragging = true;
  mouseDragStartX = e.clientX;
  mouseDragStartY = e.clientY;
  hasMouseDragged = false;
  startX = e.clientX - panX;
  startY = e.clientY - panY;
});

window.addEventListener('mousemove', (e) => {
  if (!isDragging) return;
  if (Math.hypot(e.clientX - mouseDragStartX, e.clientY - mouseDragStartY) > 4) {
    hasMouseDragged = true;
    treeCameraMode = 'manual';
  }
  panX = e.clientX - startX;
  panY = e.clientY - startY;
  updateTransform();
});

window.addEventListener('mouseup', (e) => {
  if (isDragging) {
    if (Math.hypot(e.clientX - mouseDragStartX, e.clientY - mouseDragStartY) > 4) {
      hasMouseDragged = true;
    }
    isDragging = false;
    clearTimeout(mouseDragResetTimeout);
    mouseDragResetTimeout = setTimeout(() => {
      hasMouseDragged = false;
    }, 50);
  }
});

treeViewport.addEventListener('wheel', (e) => {
  e.preventDefault();
  const rect = treeViewport.getBoundingClientRect();
  const focalX = e.clientX - rect.left;
  const focalY = e.clientY - rect.top;
  const zoomFactor = e.deltaY < 0 ? 1.1 : 0.9;
  zoomAroundPoint(zoomLevel * zoomFactor, focalX, focalY);
});

// Mobile Touch Pan & Pinch-to-Zoom
let touchDragging = false;
let touchStartClientX = 0;
let touchStartClientY = 0;
let touchStartPanX = 0;
let touchStartPanY = 0;
let pinchStartDist = 0;
let pinchStartZoom = 1.0;
let pinchStartPanX = 0;
let pinchStartPanY = 0;
let pinchStartMidX = 0;
let pinchStartMidY = 0;

treeViewport.addEventListener('touchstart', (e) => {
  clearTimeout(mouseDragResetTimeout);
  hasMouseDragged = false;
  if (e.touches.length === 1) {
    touchDragging = true;
    pinchStartDist = 0;
    touchStartClientX = e.touches[0].clientX;
    touchStartClientY = e.touches[0].clientY;
    touchStartPanX = panX;
    touchStartPanY = panY;
  } else if (e.touches.length === 2) {
    touchDragging = false;
    const rect = treeViewport.getBoundingClientRect();
    const dx = e.touches[0].clientX - e.touches[1].clientX;
    const dy = e.touches[0].clientY - e.touches[1].clientY;
    pinchStartDist = Math.hypot(dx, dy);
    pinchStartZoom = zoomLevel;
    pinchStartPanX = panX;
    pinchStartPanY = panY;
    pinchStartMidX = (e.touches[0].clientX + e.touches[1].clientX) / 2 - rect.left;
    pinchStartMidY = (e.touches[0].clientY + e.touches[1].clientY) / 2 - rect.top;
  }
}, { passive: true });

treeViewport.addEventListener('touchmove', (e) => {
  if (e.touches.length === 1 && touchDragging) {
    const dx = e.touches[0].clientX - touchStartClientX;
    const dy = e.touches[0].clientY - touchStartClientY;
    if (Math.hypot(dx, dy) > 4) {
      e.preventDefault();
      hasMouseDragged = true;
      treeCameraMode = 'manual';
      panX = touchStartPanX + dx;
      panY = touchStartPanY + dy;
      updateTransform();
    }
  } else if (e.touches.length === 2 && pinchStartDist > 0) {
    e.preventDefault();
    hasMouseDragged = true;
    treeCameraMode = 'manual';
    const rect = treeViewport.getBoundingClientRect();
    const dx = e.touches[0].clientX - e.touches[1].clientX;
    const dy = e.touches[0].clientY - e.touches[1].clientY;
    const dist = Math.hypot(dx, dy);
    if (dist > 0) {
      const midX = (e.touches[0].clientX + e.touches[1].clientX) / 2 - rect.left;
      const midY = (e.touches[0].clientY + e.touches[1].clientY) / 2 - rect.top;
      const newZoom = Math.max(0.3, Math.min(3.0, pinchStartZoom * (dist / pinchStartDist)));
      const worldX = (pinchStartMidX - pinchStartPanX) / pinchStartZoom;
      const worldY = (pinchStartMidY - pinchStartPanY) / pinchStartZoom;
      zoomLevel = newZoom;
      panX = midX - worldX * newZoom;
      panY = midY - worldY * newZoom;
      updateTransform();
    }
  }
}, { passive: false });

treeViewport.addEventListener('touchend', (e) => {
  pinchStartDist = 0;
  if (e.touches.length === 1) {
    touchDragging = true;
    touchStartClientX = e.touches[0].clientX;
    touchStartClientY = e.touches[0].clientY;
    touchStartPanX = panX;
    touchStartPanY = panY;
  } else {
    touchDragging = false;
    clearTimeout(mouseDragResetTimeout);
    mouseDragResetTimeout = setTimeout(() => {
      hasMouseDragged = false;
    }, 50);
  }
});

treeViewport.addEventListener('touchcancel', () => {
  touchDragging = false;
  pinchStartDist = 0;
  clearTimeout(mouseDragResetTimeout);
  mouseDragResetTimeout = setTimeout(() => {
    hasMouseDragged = false;
  }, 50);
});

window.addEventListener('blur', () => {
  isDragging = false;
  touchDragging = false;
  clearTimeout(mouseDragResetTimeout);
  hasMouseDragged = false;
});

zoomInBtn.addEventListener('click', () => {
  const rect = treeViewport.getBoundingClientRect();
  zoomAroundPoint(zoomLevel * 1.2, rect.width / 2, rect.height / 2);
});
zoomOutBtn.addEventListener('click', () => {
  const rect = treeViewport.getBoundingClientRect();
  zoomAroundPoint(zoomLevel / 1.2, rect.width / 2, rect.height / 2);
});
resetZoomBtn.addEventListener('click', () => {
  if (currentTreeData) {
    fitTreeTopAnchored(currentTreeData);
  } else {
    zoomLevel = 1.0;
    panX = 40;
    panY = 20;
    treeCameraMode = 'fit';
    updateTransform();
  }
});

